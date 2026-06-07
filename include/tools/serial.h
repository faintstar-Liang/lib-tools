#ifndef LT_SERIAL_H
#define LT_SERIAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_SERIAL_PATH_MAX 256

typedef struct lt_serial lt_serial_t;

typedef enum lt_serial_parity {
    LT_SERIAL_PARITY_NONE = 0,
    LT_SERIAL_PARITY_EVEN = 1,
    LT_SERIAL_PARITY_ODD = 2,
    LT_SERIAL_PARITY_MARK = 3,
    LT_SERIAL_PARITY_SPACE = 4
} lt_serial_parity_t;

typedef enum lt_serial_flow {
    LT_SERIAL_FLOW_NONE = 0,
    LT_SERIAL_FLOW_RTSCTS = 1,
    LT_SERIAL_FLOW_XONXOFF = 2,
    LT_SERIAL_FLOW_BOTH = 3
} lt_serial_flow_t;

typedef struct lt_serial_config {
    int baud;
    int data_bits;
    lt_serial_parity_t parity;
    int stop_bits;
    lt_serial_flow_t flow;
    bool nonblock;
    bool exclusive;
    bool clocal;
    bool hupcl;
} lt_serial_config_t;

typedef struct lt_serial_modem_lines {
    bool dtr;
    bool rts;
    bool cts;
    bool dsr;
    bool dcd;
    bool ri;
} lt_serial_modem_lines_t;

typedef struct lt_serial_rs485 {
    bool enabled;
    bool rts_on_send;
    bool rts_after_send;
    uint32_t delay_before_send_ms;
    uint32_t delay_after_send_ms;
} lt_serial_rs485_t;

LT_API void lt_serial_config_default(lt_serial_config_t *config);
LT_API int lt_serial_open(const char *path, const lt_serial_config_t *config, lt_serial_t **out_serial);
LT_API int lt_serial_from_fd(int fd, const char *path, const lt_serial_config_t *config,
                             bool owns_fd, lt_serial_t **out_serial);
LT_API void lt_serial_free(lt_serial_t *serial);
LT_API int lt_serial_fd(const lt_serial_t *serial);
LT_API const char *lt_serial_path(const lt_serial_t *serial);
LT_API int lt_serial_configure(lt_serial_t *serial, const lt_serial_config_t *config);
LT_API int lt_serial_get_config(const lt_serial_t *serial, lt_serial_config_t *out_config);
LT_API int lt_serial_set_nonblock(lt_serial_t *serial, bool nonblock);
LT_API int lt_serial_flush(lt_serial_t *serial, bool input, bool output);
LT_API int lt_serial_drain(lt_serial_t *serial);
LT_API int lt_serial_send_break(lt_serial_t *serial, int duration_ms);
LT_API int lt_serial_get_modem_lines(lt_serial_t *serial, lt_serial_modem_lines_t *out_lines);
LT_API int lt_serial_set_dtr(lt_serial_t *serial, bool enabled);
LT_API int lt_serial_set_rts(lt_serial_t *serial, bool enabled);
LT_API int lt_serial_set_rs485(lt_serial_t *serial, const lt_serial_rs485_t *config);
LT_API int lt_serial_get_rs485(lt_serial_t *serial, lt_serial_rs485_t *out_config);
LT_API int lt_serial_list(char paths[][LT_SERIAL_PATH_MAX], size_t max_paths, size_t *out_count);
LT_API const char *lt_serial_parity_name(lt_serial_parity_t parity);
LT_API const char *lt_serial_flow_name(lt_serial_flow_t flow);
LT_API int lt_serial_parse_parity(const char *text, lt_serial_parity_t *out_parity);
LT_API int lt_serial_parse_flow(const char *text, lt_serial_flow_t *out_flow);

#ifdef __cplusplus
}
#endif

#endif
