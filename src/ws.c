#include <tools/ws.h>

#include <tools/base64.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

typedef struct lt_sha1 {
    uint32_t state[5];
    uint64_t bit_len;
    unsigned char buffer[64];
    size_t buffer_len;
} lt_sha1_t;

static uint32_t lt_sha1_rotl(uint32_t value, unsigned bits)
{
    return (value << bits) | (value >> (32u - bits));
}

static void lt_sha1_transform(lt_sha1_t *sha, const unsigned char block[64])
{
    uint32_t words[80];
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;
    uint32_t e;
    size_t i;

    for (i = 0u; i < 16u; i++) {
        words[i] = ((uint32_t)block[i * 4u] << 24u) |
                   ((uint32_t)block[i * 4u + 1u] << 16u) |
                   ((uint32_t)block[i * 4u + 2u] << 8u) |
                   (uint32_t)block[i * 4u + 3u];
    }
    for (i = 16u; i < 80u; i++) {
        words[i] = lt_sha1_rotl(words[i - 3u] ^ words[i - 8u] ^ words[i - 14u] ^ words[i - 16u], 1u);
    }

    a = sha->state[0];
    b = sha->state[1];
    c = sha->state[2];
    d = sha->state[3];
    e = sha->state[4];

    for (i = 0u; i < 80u; i++) {
        uint32_t f;
        uint32_t k;
        uint32_t temp;

        if (i < 20u) {
            f = (b & c) | ((~b) & d);
            k = 0x5a827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcu;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6u;
        }

        temp = lt_sha1_rotl(a, 5u) + f + e + k + words[i];
        e = d;
        d = c;
        c = lt_sha1_rotl(b, 30u);
        b = a;
        a = temp;
    }

    sha->state[0] += a;
    sha->state[1] += b;
    sha->state[2] += c;
    sha->state[3] += d;
    sha->state[4] += e;
}

static void lt_sha1_init(lt_sha1_t *sha)
{
    sha->state[0] = 0x67452301u;
    sha->state[1] = 0xefcdab89u;
    sha->state[2] = 0x98badcfeu;
    sha->state[3] = 0x10325476u;
    sha->state[4] = 0xc3d2e1f0u;
    sha->bit_len = 0u;
    sha->buffer_len = 0u;
}

static void lt_sha1_update(lt_sha1_t *sha, const unsigned char *data, size_t len)
{
    size_t i;

    for (i = 0u; i < len; i++) {
        sha->buffer[sha->buffer_len++] = data[i];
        if (sha->buffer_len == sizeof(sha->buffer)) {
            lt_sha1_transform(sha, sha->buffer);
            sha->bit_len += 512u;
            sha->buffer_len = 0u;
        }
    }
}

static void lt_sha1_final(lt_sha1_t *sha, unsigned char digest[20])
{
    size_t i;
    uint64_t total_bits = sha->bit_len + sha->buffer_len * 8u;

    sha->buffer[sha->buffer_len++] = 0x80u;
    if (sha->buffer_len > 56u) {
        while (sha->buffer_len < 64u) {
            sha->buffer[sha->buffer_len++] = 0u;
        }
        lt_sha1_transform(sha, sha->buffer);
        sha->buffer_len = 0u;
    }
    while (sha->buffer_len < 56u) {
        sha->buffer[sha->buffer_len++] = 0u;
    }
    for (i = 0u; i < 8u; i++) {
        sha->buffer[56u + i] = (unsigned char)(total_bits >> (56u - i * 8u));
    }
    lt_sha1_transform(sha, sha->buffer);

    for (i = 0u; i < 5u; i++) {
        digest[i * 4u] = (unsigned char)(sha->state[i] >> 24u);
        digest[i * 4u + 1u] = (unsigned char)(sha->state[i] >> 16u);
        digest[i * 4u + 2u] = (unsigned char)(sha->state[i] >> 8u);
        digest[i * 4u + 3u] = (unsigned char)sha->state[i];
    }
}

int lt_ws_accept_key(const char *client_key, char out_key[29])
{
    static const char suffix[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    lt_sha1_t sha;
    unsigned char digest[20];

    if (client_key == NULL || out_key == NULL || client_key[0] == '\0') {
        return -EINVAL;
    }

    lt_sha1_init(&sha);
    lt_sha1_update(&sha, (const unsigned char *)client_key, strlen(client_key));
    lt_sha1_update(&sha, (const unsigned char *)suffix, strlen(suffix));
    lt_sha1_final(&sha, digest);
    return lt_base64_encode(digest, sizeof(digest), out_key, 29u);
}

int lt_ws_append_handshake_response(lt_buf_t *buf, const char *client_key)
{
    char accept[29];
    int rc;

    if (buf == NULL) {
        return -EINVAL;
    }
    rc = lt_ws_accept_key(client_key, accept);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_appendf(buf,
                          "HTTP/1.1 101 Switching Protocols\r\n"
                          "Upgrade: websocket\r\n"
                          "Connection: Upgrade\r\n"
                          "Sec-WebSocket-Accept: %s\r\n"
                          "\r\n",
                          accept);
}

int lt_ws_parse_frame(const unsigned char *data, size_t len, lt_ws_frame_t *out_frame, size_t *out_consumed)
{
    size_t offset = 2u;
    uint64_t payload_len;

    if (data == NULL || out_frame == NULL) {
        return -EINVAL;
    }
    if (len < 2u) {
        return -EAGAIN;
    }

    memset(out_frame, 0, sizeof(*out_frame));
    out_frame->fin = (data[0] & 0x80u) != 0u;
    out_frame->opcode = data[0] & 0x0fu;
    out_frame->masked = (data[1] & 0x80u) != 0u;
    payload_len = data[1] & 0x7fu;

    if (payload_len == 126u) {
        if (len < offset + 2u) {
            return -EAGAIN;
        }
        payload_len = ((uint64_t)data[offset] << 8u) | data[offset + 1u];
        offset += 2u;
    } else if (payload_len == 127u) {
        size_t i;
        if (len < offset + 8u) {
            return -EAGAIN;
        }
        payload_len = 0u;
        for (i = 0u; i < 8u; i++) {
            payload_len = (payload_len << 8u) | data[offset + i];
        }
        offset += 8u;
    }

    if (out_frame->masked) {
        if (len < offset + 4u) {
            return -EAGAIN;
        }
        memcpy(out_frame->mask, data + offset, sizeof(out_frame->mask));
        offset += 4u;
    }
    if (payload_len > (uint64_t)((size_t)-1) || len < offset + (size_t)payload_len) {
        return -EAGAIN;
    }

    out_frame->payload_len = payload_len;
    out_frame->payload_offset = offset;
    if (out_consumed != NULL) {
        *out_consumed = offset + (size_t)payload_len;
    }
    return 0;
}

int lt_ws_copy_payload(const lt_ws_frame_t *frame, const unsigned char *frame_data,
                       void *out, size_t out_size, size_t *out_len)
{
    unsigned char *dst = (unsigned char *)out;
    size_t i;

    if (frame == NULL || frame_data == NULL || dst == NULL ||
        frame->payload_len > (uint64_t)out_size || frame->payload_len > (uint64_t)((size_t)-1)) {
        return -EINVAL;
    }
    for (i = 0u; i < (size_t)frame->payload_len; i++) {
        unsigned char c = frame_data[frame->payload_offset + i];
        if (frame->masked) {
            c ^= frame->mask[i % 4u];
        }
        dst[i] = c;
    }
    if (out_len != NULL) {
        *out_len = (size_t)frame->payload_len;
    }
    return 0;
}

int lt_ws_unmask_payload(const lt_ws_frame_t *frame, const unsigned char *frame_data, char *out, size_t out_size)
{
    size_t out_len = 0u;
    int rc;

    if (frame == NULL || out_size == 0u || frame->payload_len >= out_size) {
        return -EINVAL;
    }
    rc = lt_ws_copy_payload(frame, frame_data, out, out_size - 1u, &out_len);
    if (rc != 0) {
        return rc;
    }
    out[out_len] = '\0';
    return 0;
}

static int lt_ws_append_frame(lt_buf_t *buf, uint8_t opcode, const void *payload, size_t payload_len)
{
    unsigned char header[10];
    size_t header_len = 2u;
    int rc;

    if (buf == NULL || (payload == NULL && payload_len > 0u)) {
        return -EINVAL;
    }
    header[0] = 0x80u | (opcode & 0x0fu);
    if (payload_len < 126u) {
        header[1] = (unsigned char)payload_len;
    } else if (payload_len <= 0xffffu) {
        header[1] = 126u;
        header[2] = (unsigned char)(payload_len >> 8u);
        header[3] = (unsigned char)payload_len;
        header_len = 4u;
    } else {
        size_t i;
        header[1] = 127u;
        for (i = 0u; i < 8u; i++) {
            header[2u + i] = (unsigned char)((uint64_t)payload_len >> (56u - i * 8u));
        }
        header_len = 10u;
    }
    rc = lt_buf_append(buf, header, header_len);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append(buf, payload, payload_len);
}

int lt_ws_append_text(lt_buf_t *buf, const char *text)
{
    if (text == NULL) {
        text = "";
    }
    return lt_ws_append_frame(buf, LT_WS_TEXT, text, strlen(text));
}

int lt_ws_append_binary(lt_buf_t *buf, const void *payload, size_t payload_len)
{
    return lt_ws_append_frame(buf, LT_WS_BINARY, payload, payload_len);
}

int lt_ws_append_pong(lt_buf_t *buf, const void *payload, size_t payload_len)
{
    return lt_ws_append_frame(buf, LT_WS_PONG, payload, payload_len);
}

int lt_ws_append_close(lt_buf_t *buf, uint16_t code, const char *reason)
{
    unsigned char payload[128];
    size_t len = 2u;

    payload[0] = (unsigned char)(code >> 8u);
    payload[1] = (unsigned char)code;
    if (reason != NULL) {
        size_t reason_len = strlen(reason);
        if (reason_len > sizeof(payload) - 2u) {
            reason_len = sizeof(payload) - 2u;
        }
        memcpy(payload + 2u, reason, reason_len);
        len += reason_len;
    }
    return lt_ws_append_frame(buf, LT_WS_CLOSE, payload, len);
}
