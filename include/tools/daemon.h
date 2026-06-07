#ifndef LT_DAEMON_H
#define LT_DAEMON_H

#include <stdbool.h>
#include <sys/types.h>

#include <tools/export.h>
#include <tools/loop.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_pidfile lt_pidfile_t;

typedef struct lt_daemon_options {
    bool foreground;
    const char *pidfile;
    const char *work_dir;
    mode_t umask_value;
    bool close_stdio;
} lt_daemon_options_t;

LT_API int lt_daemonize(const char *work_dir, mode_t umask_value, bool close_stdio);
LT_API int lt_daemon_apply(const lt_daemon_options_t *options, lt_pidfile_t **out_pidfile);
LT_API int lt_daemon_install_stop_signals(lt_loop_t *loop, lt_signal_t **out_sigint, lt_signal_t **out_sigterm);

LT_API int lt_pidfile_create(const char *path, lt_pidfile_t **out_pidfile);
LT_API const char *lt_pidfile_path(const lt_pidfile_t *pidfile);
LT_API int lt_pidfile_remove(lt_pidfile_t *pidfile);
LT_API void lt_pidfile_free(lt_pidfile_t *pidfile);

#ifdef __cplusplus
}
#endif

#endif
