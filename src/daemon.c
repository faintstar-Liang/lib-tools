#include <tools/daemon.h>

#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

struct lt_pidfile {
    char *path;
    int fd;
    bool removed;
};

static void lt_stop_signal_cb(lt_loop_t *loop, lt_signal_t *signal_watch, int signo, void *user_data)
{
    (void)signal_watch;
    (void)signo;
    (void)user_data;
    lt_loop_stop(loop);
}

static int lt_redirect_stdio(void)
{
    int fd;

    fd = open("/dev/null", O_RDWR);
    if (fd < 0) {
        return lt_errno_result();
    }

    if (dup2(fd, STDIN_FILENO) < 0 || dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
        int rc = lt_errno_result();
        close(fd);
        return rc;
    }

    if (fd > STDERR_FILENO) {
        close(fd);
    }

    return 0;
}

int lt_daemonize(const char *work_dir, mode_t umask_value, bool close_stdio)
{
    pid_t pid;

    pid = fork();
    if (pid < 0) {
        return lt_errno_result();
    }
    if (pid > 0) {
        _exit(0);
    }

    if (setsid() < 0) {
        return lt_errno_result();
    }

    pid = fork();
    if (pid < 0) {
        return lt_errno_result();
    }
    if (pid > 0) {
        _exit(0);
    }

    umask(umask_value);

    if (work_dir != NULL && chdir(work_dir) != 0) {
        return lt_errno_result();
    }

    if (close_stdio) {
        return lt_redirect_stdio();
    }

    return 0;
}

int lt_pidfile_create(const char *path, lt_pidfile_t **out_pidfile)
{
    lt_pidfile_t *pidfile;
    char pid_text[64];
    int fd;
    int rc;
    int len;

    if (path == NULL || *path == '\0' || out_pidfile == NULL) {
        return -EINVAL;
    }

    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) {
        return lt_errno_result();
    }

    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        rc = lt_errno_result();
        close(fd);
        return rc;
    }

    if (ftruncate(fd, 0) != 0) {
        rc = lt_errno_result();
        close(fd);
        return rc;
    }

    len = snprintf(pid_text, sizeof(pid_text), "%ld\n", (long)getpid());
    if (len < 0 || write(fd, pid_text, (size_t)len) != (ssize_t)len) {
        rc = errno == 0 ? -EIO : -errno;
        close(fd);
        return rc;
    }

    pidfile = (lt_pidfile_t *)calloc(1u, sizeof(*pidfile));
    if (pidfile == NULL) {
        close(fd);
        return -ENOMEM;
    }

    pidfile->path = lt_strdup_local(path);
    if (pidfile->path == NULL) {
        close(fd);
        free(pidfile);
        return -ENOMEM;
    }

    pidfile->fd = fd;
    *out_pidfile = pidfile;
    return 0;
}

const char *lt_pidfile_path(const lt_pidfile_t *pidfile)
{
    return pidfile == NULL ? NULL : pidfile->path;
}

int lt_pidfile_remove(lt_pidfile_t *pidfile)
{
    if (pidfile == NULL) {
        return -EINVAL;
    }

    if (!pidfile->removed && pidfile->path != NULL) {
        if (unlink(pidfile->path) != 0 && errno != ENOENT) {
            return lt_errno_result();
        }
        pidfile->removed = true;
    }

    return 0;
}

void lt_pidfile_free(lt_pidfile_t *pidfile)
{
    if (pidfile == NULL) {
        return;
    }

    (void)lt_pidfile_remove(pidfile);
    if (pidfile->fd >= 0) {
        close(pidfile->fd);
    }
    free(pidfile->path);
    free(pidfile);
}

int lt_daemon_apply(const lt_daemon_options_t *options, lt_pidfile_t **out_pidfile)
{
    lt_pidfile_t *pidfile = NULL;
    int rc;

    if (out_pidfile != NULL) {
        *out_pidfile = NULL;
    }

    if (options == NULL) {
        return -EINVAL;
    }

    if (!options->foreground) {
        rc = lt_daemonize(options->work_dir, options->umask_value, options->close_stdio);
        if (rc != 0) {
            return rc;
        }
    } else if (options->work_dir != NULL && chdir(options->work_dir) != 0) {
        return lt_errno_result();
    }

    if (options->pidfile != NULL) {
        rc = lt_pidfile_create(options->pidfile, &pidfile);
        if (rc != 0) {
            return rc;
        }
    }

    if (out_pidfile != NULL) {
        *out_pidfile = pidfile;
    } else {
        lt_pidfile_free(pidfile);
    }

    return 0;
}

int lt_daemon_install_stop_signals(lt_loop_t *loop, lt_signal_t **out_sigint, lt_signal_t **out_sigterm)
{
    lt_signal_t *sigint_watch = NULL;
    lt_signal_t *sigterm_watch = NULL;
    int rc;

    if (loop == NULL) {
        return -EINVAL;
    }

    if (out_sigint != NULL) {
        *out_sigint = NULL;
    }
    if (out_sigterm != NULL) {
        *out_sigterm = NULL;
    }

    rc = lt_signal_new(loop, SIGINT, lt_stop_signal_cb, NULL, &sigint_watch);
    if (rc != 0) {
        return rc;
    }

    rc = lt_signal_new(loop, SIGTERM, lt_stop_signal_cb, NULL, &sigterm_watch);
    if (rc != 0) {
        lt_signal_free(sigint_watch);
        return rc;
    }

    if (out_sigint != NULL) {
        *out_sigint = sigint_watch;
    }
    if (out_sigterm != NULL) {
        *out_sigterm = sigterm_watch;
    }

    return 0;
}
