#include <tools/tools.h>

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct minid_state {
    int ticks;
} minid_state_t;

static void on_tick(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    minid_state_t *state = (minid_state_t *)user_data;

    (void)loop;
    (void)timer;

    state->ticks++;
    lt_log_info("minid heartbeat %d", state->ticks);
}

int main(int argc, char **argv)
{
    bool foreground = true;
    bool help = false;
    int interval_ms = 1000;
    const char *config_path = NULL;
    const char *pidfile_path = "/tmp/minid.pid";
    lt_option_t options[] = {
        {"foreground", 'f', LT_OPT_BOOL, &foreground, "run in foreground"},
        {"config", 'c', LT_OPT_STRING, &config_path, "configuration file"},
        {"pidfile", 'p', LT_OPT_STRING, &pidfile_path, "pidfile path"},
        {"interval", 'i', LT_OPT_INT, &interval_ms, "heartbeat interval in milliseconds"},
        {"help", 'h', LT_OPT_BOOL, &help, "show usage"},
    };
    lt_config_t *config = NULL;
    lt_loop_t *loop = NULL;
    lt_pidfile_t *pidfile = NULL;
    lt_signal_t *sigint_watch = NULL;
    lt_signal_t *sigterm_watch = NULL;
    lt_timer_t *timer = NULL;
    minid_state_t state = {0};
    int rc;

    rc = lt_options_parse(options, sizeof(options) / sizeof(options[0]), argc, argv, NULL);
    if (rc != 0 || help) {
        lt_options_print_usage(rc == 0 ? stdout : stderr, argv[0], options, sizeof(options) / sizeof(options[0]));
        return rc == 0 ? 0 : 1;
    }

    if (config_path != NULL) {
        const char *configured_pidfile;

        rc = lt_config_load(config_path, &config);
        if (rc != 0) {
            fprintf(stderr, "failed to load %s: %s\n", config_path, lt_strerror(rc));
            return 1;
        }

        (void)lt_config_get_int(config, "daemon", "interval_ms", &interval_ms);
        if (lt_config_get_string(config, "daemon", "pidfile", &configured_pidfile) == 0) {
            pidfile_path = configured_pidfile;
        }
        (void)lt_config_get_bool(config, "daemon", "foreground", &foreground);
    }

    if (interval_ms <= 0) {
        fprintf(stderr, "interval must be greater than zero\n");
        lt_config_free(config);
        return 1;
    }

    rc = lt_daemon_apply(&(lt_daemon_options_t){
                             .foreground = foreground,
                             .pidfile = pidfile_path,
                             .work_dir = foreground ? NULL : "/",
                             .umask_value = 022,
                             .close_stdio = !foreground,
                         },
                         &pidfile);
    if (rc != 0) {
        fprintf(stderr, "failed to prepare daemon: %s\n", lt_strerror(rc));
        lt_config_free(config);
        return 1;
    }

    rc = lt_loop_new(&loop);
    if (rc != 0) {
        fprintf(stderr, "failed to create loop: %s\n", lt_strerror(rc));
        lt_pidfile_free(pidfile);
        lt_config_free(config);
        return 1;
    }

    rc = lt_daemon_install_stop_signals(loop, &sigint_watch, &sigterm_watch);
    if (rc != 0) {
        fprintf(stderr, "failed to install signal handlers: %s\n", lt_strerror(rc));
        lt_loop_free(loop);
        lt_pidfile_free(pidfile);
        lt_config_free(config);
        return 1;
    }

    rc = lt_timer_new(loop, (uint64_t)interval_ms, (uint64_t)interval_ms, on_tick, &state, &timer);
    if (rc != 0) {
        fprintf(stderr, "failed to create timer: %s\n", lt_strerror(rc));
        lt_loop_free(loop);
        lt_pidfile_free(pidfile);
        lt_config_free(config);
        return 1;
    }

    lt_log_info("minid started; pidfile=%s interval_ms=%d", pidfile_path, interval_ms);
    rc = lt_loop_run(loop);
    if (rc != 0) {
        fprintf(stderr, "loop failed: %s\n", lt_strerror(rc));
    }

    lt_timer_free(timer);
    lt_signal_free(sigint_watch);
    lt_signal_free(sigterm_watch);
    lt_loop_free(loop);
    lt_pidfile_free(pidfile);
    lt_config_free(config);
    return rc == 0 ? 0 : 1;
}
