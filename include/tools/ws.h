#ifndef LT_WS_H
#define LT_WS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    LT_WS_CONTINUATION = 0x0,
    LT_WS_TEXT = 0x1,
    LT_WS_BINARY = 0x2,
    LT_WS_CLOSE = 0x8,
    LT_WS_PING = 0x9,
    LT_WS_PONG = 0xA
};

typedef struct lt_ws_frame {
    bool fin;
    uint8_t opcode;
    bool masked;
    uint64_t payload_len;
    size_t payload_offset;
    uint8_t mask[4];
} lt_ws_frame_t;

LT_API int lt_ws_accept_key(const char *client_key, char out_key[29]);
LT_API int lt_ws_append_handshake_response(lt_buf_t *buf, const char *client_key);
LT_API int lt_ws_parse_frame(const unsigned char *data, size_t len, lt_ws_frame_t *out_frame, size_t *out_consumed);
LT_API int lt_ws_copy_payload(const lt_ws_frame_t *frame, const unsigned char *frame_data,
                              void *out, size_t out_size, size_t *out_len);
LT_API int lt_ws_unmask_payload(const lt_ws_frame_t *frame, const unsigned char *frame_data, char *out, size_t out_size);
LT_API int lt_ws_append_text(lt_buf_t *buf, const char *text);
LT_API int lt_ws_append_binary(lt_buf_t *buf, const void *payload, size_t payload_len);
LT_API int lt_ws_append_pong(lt_buf_t *buf, const void *payload, size_t payload_len);
LT_API int lt_ws_append_close(lt_buf_t *buf, uint16_t code, const char *reason);

#ifdef __cplusplus
}
#endif

#endif
