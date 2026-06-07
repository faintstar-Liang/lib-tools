#ifndef LT_TELNET_H
#define LT_TELNET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_telnet lt_telnet_t;

enum {
    LT_TELNET_SE = 240,
    LT_TELNET_NOP = 241,
    LT_TELNET_DATA_MARK = 242,
    LT_TELNET_BREAK = 243,
    LT_TELNET_IP = 244,
    LT_TELNET_AO = 245,
    LT_TELNET_AYT = 246,
    LT_TELNET_EC = 247,
    LT_TELNET_EL = 248,
    LT_TELNET_GA = 249,
    LT_TELNET_SB = 250,
    LT_TELNET_WILL = 251,
    LT_TELNET_WONT = 252,
    LT_TELNET_DO = 253,
    LT_TELNET_DONT = 254,
    LT_TELNET_IAC = 255
};

enum {
    LT_TELNET_OPT_BINARY = 0,
    LT_TELNET_OPT_ECHO = 1,
    LT_TELNET_OPT_SGA = 3,
    LT_TELNET_OPT_TERMINAL_TYPE = 24,
    LT_TELNET_OPT_NAWS = 31,
    LT_TELNET_OPT_LINEMODE = 34
};

LT_API int lt_telnet_new(lt_telnet_t **out_telnet);
LT_API void lt_telnet_free(lt_telnet_t *telnet);
LT_API void lt_telnet_reset(lt_telnet_t *telnet);
LT_API void lt_telnet_set_basic_policy(lt_telnet_t *telnet, bool accept_echo, bool accept_sga);
LT_API int lt_telnet_feed(lt_telnet_t *telnet, const void *input, size_t len,
                          lt_buf_t *payload, lt_buf_t *reply);
LT_API int lt_telnet_append_command(lt_buf_t *buf, uint8_t command, uint8_t option);
LT_API int lt_telnet_append_escaped(lt_buf_t *buf, const void *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif
