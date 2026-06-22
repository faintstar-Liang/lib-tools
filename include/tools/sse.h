#ifndef LT_SSE_H
#define LT_SSE_H

#include <stddef.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * lt_sse builds Server-Sent Events (SSE) frames on top of an lt_buf_t. SSE is
 * the W3C "text/event-stream" wire format used for one-way HTTP streaming
 * (eventsource on the browser side, curl-friendly on the CLI side).
 *
 * The module only formats bytes; the caller owns the HTTP response status and
 * headers, the connection lifecycle, and the write loop. It is intended as a
 * small shared helper so daemons do not each reinvent the framing rules
 * (multi-line data, id/event fields, heartbeat comments).
 *
 * All functions return 0 on success or a negative errno value on failure.
 */

/* Append the SSE response headers to buf:
 *     Content-Type: text/event-stream; charset=utf-8
 *     Cache-Control: no-cache
 *     Connection: keep-alive
 * Followed by the blank line that ends the HTTP header section.
 *
 * status and optional extra_headers may be supplied; pass NULL for
 * extra_headers when not needed. The extra_headers string (if any) must
 * already be a complete set of "Name: value\r\n" lines. */
LT_API int lt_sse_append_headers(lt_buf_t *buf, int status, const char *extra_headers);

/* Append one SSE event to buf. event, id, and data may each be NULL.
 *
 * Rules implemented:
 *   - event:  emits a single "event: <event>\n" line (no embedded newlines).
 *   - id:     emits a single "id: <id>\n" line (no embedded newlines).
 *   - data:   one "data: <line>\n" per source line; an empty source string
 *             still emits "data:\n". A trailing newline in data is treated
 *             as a final empty line.
 *   - the frame is terminated by an extra blank "\n" so the client dispatches
 *     it as a complete message. */
LT_API int lt_sse_append_event(lt_buf_t *buf, const char *event, const char *id,
                               const char *data);

/* Same as lt_sse_append_event but takes the data payload as bytes+length so
 * callers can stream binary-safe content up to the moment of framing. Newlines
 * inside the payload are still split into multiple "data:" lines per spec. */
LT_API int lt_sse_append_event_n(lt_buf_t *buf, const char *event, const char *id,
                                 const void *data, size_t len);

/* Append a heartbeat comment frame (": \n\n"). Proxies and browsers keep idle
 * SSE connections alive when comments flow periodically. */
LT_API int lt_sse_append_heartbeat(lt_buf_t *buf);

#ifdef __cplusplus
}
#endif

#endif
