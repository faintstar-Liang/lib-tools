#ifndef LT_LOOP_H
#define LT_LOOP_H

#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_loop lt_loop_t;
typedef struct lt_fd lt_fd_t;
typedef struct lt_timer lt_timer_t;
typedef struct lt_signal lt_signal_t;

enum {
    LT_FD_READABLE = 1u << 0,
    LT_FD_WRITABLE = 1u << 1,
    LT_FD_ERROR = 1u << 2,
    LT_FD_HANGUP = 1u << 3
};

typedef void (*lt_fd_cb)(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data);
typedef void (*lt_timer_cb)(lt_loop_t *loop, lt_timer_t *timer, void *user_data);
typedef void (*lt_signal_cb)(lt_loop_t *loop, lt_signal_t *signal, int signo, void *user_data);

LT_API int lt_loop_new(lt_loop_t **out_loop);
LT_API void lt_loop_free(lt_loop_t *loop);
LT_API int lt_loop_run(lt_loop_t *loop);
LT_API void lt_loop_stop(lt_loop_t *loop);

LT_API int lt_fd_watch(lt_loop_t *loop, int fd, uint32_t events, lt_fd_cb callback, void *user_data, lt_fd_t **out_watch);
LT_API int lt_fd_update(lt_fd_t *watch, uint32_t events);
LT_API void lt_fd_free(lt_fd_t *watch);

LT_API int lt_timer_new(lt_loop_t *loop, uint64_t timeout_ms, uint64_t repeat_ms, lt_timer_cb callback, void *user_data, lt_timer_t **out_timer);
LT_API int lt_timer_reset(lt_timer_t *timer, uint64_t timeout_ms, uint64_t repeat_ms);
LT_API void lt_timer_free(lt_timer_t *timer);

LT_API int lt_signal_new(lt_loop_t *loop, int signo, lt_signal_cb callback, void *user_data, lt_signal_t **out_signal);
LT_API void lt_signal_free(lt_signal_t *signal);

#ifdef __cplusplus
}
#endif

#endif
