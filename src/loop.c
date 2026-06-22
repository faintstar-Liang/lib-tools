#include <tools/loop.h>

#include <tools/compat.h>
#include "util.h"

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#elif defined(__APPLE__) || defined(__BSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#include <sys/event.h>
#include <sys/time.h>
#else
#error "lt_loop: unsupported platform (needs epoll or kqueue)"
#endif

typedef enum lt_watch_type {
    LT_WATCH_FD = 1,
    LT_WATCH_TIMER = 2,
    LT_WATCH_SIGNAL = 3
} lt_watch_type_t;

typedef struct lt_watch {
    lt_watch_type_t type;
    lt_loop_t *loop;
    int fd;
    struct lt_watch *prev;
    struct lt_watch *next;
} lt_watch_t;

struct lt_loop {
#if defined(__linux__)
    int epoll_fd;
#elif defined(__APPLE__) || defined(__BSD__)
    int kq;
#endif
    bool stop;
    lt_watch_t *watchers;
};

struct lt_fd {
    lt_watch_t base;
    int user_fd;
    uint32_t events;
    lt_fd_cb callback;
    void *user_data;
};

struct lt_timer {
    lt_watch_t base;
    uint64_t timeout_ms;
    uint64_t repeat_ms;
    lt_timer_cb callback;
    void *user_data;
#if defined(__APPLE__) || defined(__BSD__)
    /* On kqueue we do not keep an fd for timers; the timer is identified by
     * its position in the kevent list. We keep a monotonic id so the dispatch
     * loop can correlate a fired timer kevent back to this struct. */
    uint64_t timer_id;
#endif
};

struct lt_signal {
    lt_watch_t base;
    int signo;
    lt_signal_cb callback;
    void *user_data;
};

/* ------------------------------------------------------------------ */
/* Linux backend: epoll + timerfd + signalfd                           */
/* ------------------------------------------------------------------ */

#ifdef __linux__

static void lt_watch_link(lt_loop_t *loop, lt_watch_t *watch)
{
    watch->loop = loop;
    watch->prev = NULL;
    watch->next = loop->watchers;
    if (loop->watchers != NULL) {
        loop->watchers->prev = watch;
    }
    loop->watchers = watch;
}

static void lt_watch_unlink(lt_watch_t *watch)
{
    lt_loop_t *loop = watch->loop;

    if (loop == NULL) {
        return;
    }
    if (watch->prev != NULL) {
        watch->prev->next = watch->next;
    } else {
        loop->watchers = watch->next;
    }
    if (watch->next != NULL) {
        watch->next->prev = watch->prev;
    }
    watch->loop = NULL;
    watch->prev = NULL;
    watch->next = NULL;
}

static uint32_t lt_events_to_epoll(uint32_t events)
{
    uint32_t out = 0u;

    if ((events & LT_FD_READABLE) != 0u) {
        out |= EPOLLIN;
    }
    if ((events & LT_FD_WRITABLE) != 0u) {
        out |= EPOLLOUT;
    }
    return out;
}

static uint32_t lt_events_from_epoll(uint32_t events)
{
    uint32_t out = 0u;

    if ((events & EPOLLIN) != 0u) {
        out |= LT_FD_READABLE;
    }
    if ((events & EPOLLOUT) != 0u) {
        out |= LT_FD_WRITABLE;
    }
    if ((events & EPOLLERR) != 0u) {
        out |= LT_FD_ERROR;
    }
    if ((events & EPOLLHUP) != 0u) {
        out |= LT_FD_HANGUP;
    }
    return out;
}

static int lt_epoll_add(lt_loop_t *loop, lt_watch_t *watch, uint32_t events)
{
    struct epoll_event event;

    memset(&event, 0, sizeof(event));
    event.events = events;
    event.data.ptr = watch;
    if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, watch->fd, &event) != 0) {
        return lt_errno_result();
    }
    return 0;
}

static void lt_epoll_del(lt_watch_t *watch)
{
    if (watch->loop != NULL && watch->fd >= 0) {
        (void)epoll_ctl(watch->loop->epoll_fd, EPOLL_CTL_DEL, watch->fd, NULL);
    }
}

static void lt_timer_fill_spec(uint64_t timeout_ms, uint64_t repeat_ms, struct itimerspec *spec)
{
    memset(spec, 0, sizeof(*spec));
    spec->it_value.tv_sec = (time_t)(timeout_ms / 1000u);
    spec->it_value.tv_nsec = (long)((timeout_ms % 1000u) * 1000000u);
    spec->it_interval.tv_sec = (time_t)(repeat_ms / 1000u);
    spec->it_interval.tv_nsec = (long)((repeat_ms % 1000u) * 1000000u);
}

int lt_loop_new(lt_loop_t **out_loop)
{
    lt_loop_t *loop;

    if (out_loop == NULL) {
        return -EINVAL;
    }
    loop = (lt_loop_t *)calloc(1u, sizeof(*loop));
    if (loop == NULL) {
        return -ENOMEM;
    }
    loop->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (loop->epoll_fd < 0) {
        int rc = lt_errno_result();
        free(loop);
        return rc;
    }
    *out_loop = loop;
    return 0;
}

void lt_loop_free(lt_loop_t *loop)
{
    if (loop == NULL) {
        return;
    }
    while (loop->watchers != NULL) {
        lt_watch_t *watch = loop->watchers;
        switch (watch->type) {
        case LT_WATCH_FD:
            lt_fd_free((lt_fd_t *)watch);
            break;
        case LT_WATCH_TIMER:
            lt_timer_free((lt_timer_t *)watch);
            break;
        case LT_WATCH_SIGNAL:
            lt_signal_free((lt_signal_t *)watch);
            break;
        default:
            lt_watch_unlink(watch);
            free(watch);
            break;
        }
    }
    if (loop->epoll_fd >= 0) {
        close(loop->epoll_fd);
    }
    free(loop);
}

int lt_loop_run(lt_loop_t *loop)
{
    enum { LT_MAX_EVENTS = 32 };

    if (loop == NULL) {
        return -EINVAL;
    }
    loop->stop = false;
    while (!loop->stop) {
        struct epoll_event events[LT_MAX_EVENTS];
        int count;
        int i;

        count = epoll_wait(loop->epoll_fd, events, LT_MAX_EVENTS, -1);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return lt_errno_result();
        }
        for (i = 0; i < count; i++) {
            lt_watch_t *watch = (lt_watch_t *)events[i].data.ptr;
            if (watch == NULL || watch->loop != loop) {
                continue;
            }
            if (watch->type == LT_WATCH_FD) {
                lt_fd_t *fd_watch = (lt_fd_t *)watch;
                if (fd_watch->callback != NULL) {
                    fd_watch->callback(loop, fd_watch, fd_watch->user_fd,
                                       lt_events_from_epoll(events[i].events), fd_watch->user_data);
                }
            } else if (watch->type == LT_WATCH_TIMER) {
                lt_timer_t *timer = (lt_timer_t *)watch;
                uint64_t expirations = 0u;
                ssize_t read_len = read(timer->base.fd, &expirations, sizeof(expirations));
                if (read_len < 0 && errno != EAGAIN && errno != EINTR) {
                    return lt_errno_result();
                }
                if (timer->callback != NULL) {
                    timer->callback(loop, timer, timer->user_data);
                }
            } else if (watch->type == LT_WATCH_SIGNAL) {
                lt_signal_t *signal_watch = (lt_signal_t *)watch;
                struct signalfd_siginfo info;
                ssize_t read_len;
                do {
                    read_len = read(signal_watch->base.fd, &info, sizeof(info));
                } while (read_len < 0 && errno == EINTR);
                if (read_len < 0 && errno != EAGAIN) {
                    return lt_errno_result();
                }
                if (read_len == (ssize_t)sizeof(info) && signal_watch->callback != NULL) {
                    signal_watch->callback(loop, signal_watch, (int)info.ssi_signo, signal_watch->user_data);
                }
            }
            if (loop->stop) {
                break;
            }
        }
    }
    return 0;
}

void lt_loop_stop(lt_loop_t *loop)
{
    if (loop != NULL) {
        loop->stop = true;
    }
}

int lt_fd_watch(lt_loop_t *loop, int fd, uint32_t events, lt_fd_cb callback, void *user_data, lt_fd_t **out_watch)
{
    lt_fd_t *watch;
    int rc;

    if (loop == NULL || fd < 0 || callback == NULL || out_watch == NULL ||
        (events & (LT_FD_READABLE | LT_FD_WRITABLE)) == 0u) {
        return -EINVAL;
    }
    watch = (lt_fd_t *)calloc(1u, sizeof(*watch));
    if (watch == NULL) {
        return -ENOMEM;
    }
    watch->base.type = LT_WATCH_FD;
    watch->base.fd = fd;
    watch->user_fd = fd;
    watch->events = events;
    watch->callback = callback;
    watch->user_data = user_data;
    rc = lt_epoll_add(loop, &watch->base, lt_events_to_epoll(events) | EPOLLERR | EPOLLHUP);
    if (rc != 0) {
        free(watch);
        return rc;
    }
    lt_watch_link(loop, &watch->base);
    *out_watch = watch;
    return 0;
}

int lt_fd_update(lt_fd_t *watch, uint32_t events)
{
    struct epoll_event event;

    if (watch == NULL || watch->base.loop == NULL ||
        (events & (LT_FD_READABLE | LT_FD_WRITABLE)) == 0u) {
        return -EINVAL;
    }
    memset(&event, 0, sizeof(event));
    event.events = lt_events_to_epoll(events) | EPOLLERR | EPOLLHUP;
    event.data.ptr = &watch->base;
    if (epoll_ctl(watch->base.loop->epoll_fd, EPOLL_CTL_MOD, watch->base.fd, &event) != 0) {
        return lt_errno_result();
    }
    watch->events = events;
    return 0;
}

void lt_fd_free(lt_fd_t *watch)
{
    if (watch == NULL) {
        return;
    }
    lt_epoll_del(&watch->base);
    lt_watch_unlink(&watch->base);
    free(watch);
}

int lt_timer_new(lt_loop_t *loop, uint64_t timeout_ms, uint64_t repeat_ms, lt_timer_cb callback, void *user_data, lt_timer_t **out_timer)
{
    lt_timer_t *timer;
    struct itimerspec spec;
    int rc;

    if (loop == NULL || callback == NULL || out_timer == NULL || timeout_ms == 0u) {
        return -EINVAL;
    }
    timer = (lt_timer_t *)calloc(1u, sizeof(*timer));
    if (timer == NULL) {
        return -ENOMEM;
    }
    timer->base.type = LT_WATCH_TIMER;
    timer->base.fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    timer->timeout_ms = timeout_ms;
    timer->repeat_ms = repeat_ms;
    timer->callback = callback;
    timer->user_data = user_data;
    if (timer->base.fd < 0) {
        rc = lt_errno_result();
        free(timer);
        return rc;
    }
    lt_timer_fill_spec(timeout_ms, repeat_ms, &spec);
    if (timerfd_settime(timer->base.fd, 0, &spec, NULL) != 0) {
        rc = lt_errno_result();
        close(timer->base.fd);
        free(timer);
        return rc;
    }
    rc = lt_epoll_add(loop, &timer->base, EPOLLIN);
    if (rc != 0) {
        close(timer->base.fd);
        free(timer);
        return rc;
    }
    lt_watch_link(loop, &timer->base);
    *out_timer = timer;
    return 0;
}

int lt_timer_reset(lt_timer_t *timer, uint64_t timeout_ms, uint64_t repeat_ms)
{
    struct itimerspec spec;

    if (timer == NULL || timer->base.fd < 0 || timeout_ms == 0u) {
        return -EINVAL;
    }
    lt_timer_fill_spec(timeout_ms, repeat_ms, &spec);
    if (timerfd_settime(timer->base.fd, 0, &spec, NULL) != 0) {
        return lt_errno_result();
    }
    timer->timeout_ms = timeout_ms;
    timer->repeat_ms = repeat_ms;
    return 0;
}

void lt_timer_free(lt_timer_t *timer)
{
    if (timer == NULL) {
        return;
    }
    lt_epoll_del(&timer->base);
    lt_watch_unlink(&timer->base);
    if (timer->base.fd >= 0) {
        close(timer->base.fd);
    }
    free(timer);
}

int lt_signal_new(lt_loop_t *loop, int signo, lt_signal_cb callback, void *user_data, lt_signal_t **out_signal)
{
    lt_signal_t *signal_watch;
    sigset_t mask;
    int rc;

    if (loop == NULL || signo <= 0 || callback == NULL || out_signal == NULL) {
        return -EINVAL;
    }
    signal_watch = (lt_signal_t *)calloc(1u, sizeof(*signal_watch));
    if (signal_watch == NULL) {
        return -ENOMEM;
    }
    sigemptyset(&mask);
    sigaddset(&mask, signo);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) {
        rc = lt_errno_result();
        free(signal_watch);
        return rc;
    }
    signal_watch->base.fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (signal_watch->base.fd < 0) {
        rc = lt_errno_result();
        free(signal_watch);
        return rc;
    }
    signal_watch->base.type = LT_WATCH_SIGNAL;
    signal_watch->signo = signo;
    signal_watch->callback = callback;
    signal_watch->user_data = user_data;
    rc = lt_epoll_add(loop, &signal_watch->base, EPOLLIN);
    if (rc != 0) {
        close(signal_watch->base.fd);
        free(signal_watch);
        return rc;
    }
    lt_watch_link(loop, &signal_watch->base);
    *out_signal = signal_watch;
    return 0;
}

void lt_signal_free(lt_signal_t *signal_watch)
{
    if (signal_watch == NULL) {
        return;
    }
    lt_epoll_del(&signal_watch->base);
    lt_watch_unlink(&signal_watch->base);
    if (signal_watch->base.fd >= 0) {
        close(signal_watch->base.fd);
    }
    free(signal_watch);
}

#endif /* __linux__ */

/* ------------------------------------------------------------------ */
/* macOS / BSD backend: kqueue                                         */
/* ------------------------------------------------------------------ */

#if defined(__APPLE__) || defined(__BSD__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)

static void lt_watch_link(lt_loop_t *loop, lt_watch_t *watch)
{
    watch->loop = loop;
    watch->prev = NULL;
    watch->next = loop->watchers;
    if (loop->watchers != NULL) {
        loop->watchers->prev = watch;
    }
    loop->watchers = watch;
}

static void lt_watch_unlink(lt_watch_t *watch)
{
    lt_loop_t *loop = watch->loop;

    if (loop == NULL) {
        return;
    }
    if (watch->prev != NULL) {
        watch->prev->next = watch->next;
    } else {
        loop->watchers = watch->next;
    }
    if (watch->next != NULL) {
        watch->next->prev = watch->prev;
    }
    watch->loop = NULL;
    watch->prev = NULL;
    watch->next = NULL;
}

static uint32_t lt_events_from_kqueue(int filter, uint16_t flags)
{
    uint32_t out = 0u;

    if (filter == EVFILT_READ) {
        out |= LT_FD_READABLE;
    }
    if (filter == EVFILT_WRITE) {
        out |= LT_FD_WRITABLE;
    }
    if ((flags & EV_ERROR) != 0u) {
        out |= LT_FD_ERROR;
    }
    if ((flags & EV_EOF) != 0u) {
        out |= LT_FD_HANGUP;
    }
    return out;
}

int lt_loop_new(lt_loop_t **out_loop)
{
    lt_loop_t *loop;

    if (out_loop == NULL) {
        return -EINVAL;
    }
    loop = (lt_loop_t *)calloc(1u, sizeof(*loop));
    if (loop == NULL) {
        return -ENOMEM;
    }
    loop->kq = kqueue();
    if (loop->kq < 0) {
        int rc = lt_errno_result();
        free(loop);
        return rc;
    }
    (void)lt_fd_set_cloexec(loop->kq);
    *out_loop = loop;
    return 0;
}

void lt_loop_free(lt_loop_t *loop)
{
    if (loop == NULL) {
        return;
    }
    while (loop->watchers != NULL) {
        lt_watch_t *watch = loop->watchers;
        switch (watch->type) {
        case LT_WATCH_FD:
            lt_fd_free((lt_fd_t *)watch);
            break;
        case LT_WATCH_TIMER:
            lt_timer_free((lt_timer_t *)watch);
            break;
        case LT_WATCH_SIGNAL:
            lt_signal_free((lt_signal_t *)watch);
            break;
        default:
            lt_watch_unlink(watch);
            free(watch);
            break;
        }
    }
    if (loop->kq >= 0) {
        close(loop->kq);
    }
    free(loop);
}

int lt_loop_run(lt_loop_t *loop)
{
    enum { LT_MAX_EVENTS = 32 };

    if (loop == NULL) {
        return -EINVAL;
    }
    loop->stop = false;
    while (!loop->stop) {
        struct kevent events[LT_MAX_EVENTS];
        int count;
        int i;

        count = kevent(loop->kq, NULL, 0, events, LT_MAX_EVENTS, NULL);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return lt_errno_result();
        }
        for (i = 0; i < count; i++) {
            lt_watch_t *watch = (lt_watch_t *)events[i].udata;
            if (watch == NULL || watch->loop != loop) {
                continue;
            }
            if (watch->type == LT_WATCH_FD) {
                lt_fd_t *fd_watch = (lt_fd_t *)watch;
                if (fd_watch->callback != NULL) {
                    fd_watch->callback(loop, fd_watch, fd_watch->user_fd,
                                       lt_events_from_kqueue(events[i].filter, events[i].flags),
                                       fd_watch->user_data);
                }
            } else if (watch->type == LT_WATCH_TIMER) {
                lt_timer_t *timer = (lt_timer_t *)watch;
                if (timer->callback != NULL) {
                    timer->callback(loop, timer, timer->user_data);
                }
            } else if (watch->type == LT_WATCH_SIGNAL) {
                lt_signal_t *signal_watch = (lt_signal_t *)watch;
                if (signal_watch->callback != NULL) {
                    signal_watch->callback(loop, signal_watch, (int)events[i].ident, signal_watch->user_data);
                }
            }
            if (loop->stop) {
                break;
            }
        }
    }
    return 0;
}

void lt_loop_stop(lt_loop_t *loop)
{
    if (loop != NULL) {
        loop->stop = true;
    }
}

int lt_fd_watch(lt_loop_t *loop, int fd, uint32_t events, lt_fd_cb callback, void *user_data, lt_fd_t **out_watch)
{
    lt_fd_t *watch;
    struct kevent changelist[2];
    int nchanges = 0;

    if (loop == NULL || fd < 0 || callback == NULL || out_watch == NULL ||
        (events & (LT_FD_READABLE | LT_FD_WRITABLE)) == 0u) {
        return -EINVAL;
    }
    watch = (lt_fd_t *)calloc(1u, sizeof(*watch));
    if (watch == NULL) {
        return -ENOMEM;
    }
    watch->base.type = LT_WATCH_FD;
    watch->base.fd = fd;
    watch->base.loop = loop;
    watch->user_fd = fd;
    watch->events = events;
    watch->callback = callback;
    watch->user_data = user_data;

    /* kqueue identifies fd watchers by (ident=fd, filter). EV_CLEAR keeps it
     * edge-triggered like epoll; we re-arm by not setting EV_ONESHOT. */
    if ((events & LT_FD_READABLE) != 0u) {
        EV_SET(&changelist[nchanges], (uintptr_t)fd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, &watch->base);
        nchanges++;
    }
    if ((events & LT_FD_WRITABLE) != 0u) {
        EV_SET(&changelist[nchanges], (uintptr_t)fd, EVFILT_WRITE, EV_ADD | EV_CLEAR, 0, 0, &watch->base);
        nchanges++;
    }
    if (kevent(loop->kq, changelist, nchanges, NULL, 0, NULL) < 0) {
        int rc = lt_errno_result();
        free(watch);
        return rc;
    }
    lt_watch_link(loop, &watch->base);
    *out_watch = watch;
    return 0;
}

int lt_fd_update(lt_fd_t *watch, uint32_t events)
{
    struct kevent changelist[2];
    int nchanges = 0;
    lt_loop_t *loop;

    if (watch == NULL || watch->base.loop == NULL ||
        (events & (LT_FD_READABLE | LT_FD_WRITABLE)) == 0u) {
        return -EINVAL;
    }
    loop = watch->base.loop;

    /* Rebuild the read/write filter set: delete the ones we no longer want
     * and add the ones we newly want. */
    bool want_read = (events & LT_FD_READABLE) != 0u;
    bool want_write = (events & LT_FD_WRITABLE) != 0u;
    bool had_read = (watch->events & LT_FD_READABLE) != 0u;
    bool had_write = (watch->events & LT_FD_WRITABLE) != 0u;

    if (had_read && !want_read) {
        EV_SET(&changelist[nchanges], (uintptr_t)watch->base.fd, EVFILT_READ, EV_DELETE, 0, 0, NULL);
        nchanges++;
    }
    if (had_write && !want_write) {
        EV_SET(&changelist[nchanges], (uintptr_t)watch->base.fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
        nchanges++;
    }
    if (!had_read && want_read) {
        EV_SET(&changelist[nchanges], (uintptr_t)watch->base.fd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, &watch->base);
        nchanges++;
    }
    if (!had_write && want_write) {
        EV_SET(&changelist[nchanges], (uintptr_t)watch->base.fd, EVFILT_WRITE, EV_ADD | EV_CLEAR, 0, 0, &watch->base);
        nchanges++;
    }
    if (nchanges > 0 && kevent(loop->kq, changelist, nchanges, NULL, 0, NULL) < 0) {
        return lt_errno_result();
    }
    watch->events = events;
    return 0;
}

void lt_fd_free(lt_fd_t *watch)
{
    if (watch == NULL) {
        return;
    }
    if (watch->base.loop != NULL && watch->base.fd >= 0) {
        struct kevent changelist[2];
        int n = 0;
        if ((watch->events & LT_FD_READABLE) != 0u) {
            EV_SET(&changelist[n], (uintptr_t)watch->base.fd, EVFILT_READ, EV_DELETE, 0, 0, NULL);
            n++;
        }
        if ((watch->events & LT_FD_WRITABLE) != 0u) {
            EV_SET(&changelist[n], (uintptr_t)watch->base.fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
            n++;
        }
        if (n > 0) {
            (void)kevent(watch->base.loop->kq, changelist, n, NULL, 0, NULL);
        }
    }
    lt_watch_unlink(&watch->base);
    free(watch);
}

int lt_timer_new(lt_loop_t *loop, uint64_t timeout_ms, uint64_t repeat_ms, lt_timer_cb callback, void *user_data, lt_timer_t **out_timer)
{
    lt_timer_t *timer;
    struct kevent change;
    /* kqueue timer periods are in milliseconds when the flag NOTE_USECONDS
     * is not set and the unit default is milliseconds on macOS. On FreeBSD
     * the unit is milliseconds by default too. */
    uint64_t period_ms = repeat_ms != 0u ? repeat_ms : timeout_ms;

    if (loop == NULL || callback == NULL || out_timer == NULL || timeout_ms == 0u) {
        return -EINVAL;
    }
    timer = (lt_timer_t *)calloc(1u, sizeof(*timer));
    if (timer == NULL) {
        return -ENOMEM;
    }
    timer->base.type = LT_WATCH_TIMER;
    timer->base.fd = -1; /* kqueue timers are not fd-backed */
    timer->base.loop = loop;
    timer->timeout_ms = timeout_ms;
    timer->repeat_ms = repeat_ms;
    timer->callback = callback;
    timer->user_data = user_data;
    timer->timer_id = (uint64_t)(intptr_t)timer; /* unique id = struct address */

    /* ident is the timer id; EV_ADD registers; the data field carries the
     * repeat period in ms. We use a one-shot first-fire via the data field
     * representing the initial timeout, then rely on repeat by leaving the
     * kevent armed (kqueue re-fires at the data interval when not ONESHOT). */
    EV_SET(&change, (uintptr_t)timer->timer_id, EVFILT_TIMER,
           EV_ADD, NOTE_NSECONDS == 0 ? 0 : 0,
           period_ms, &timer->base);
    if (kevent(loop->kq, &change, 1, NULL, 0, NULL) < 0) {
        int rc = lt_errno_result();
        free(timer);
        return rc;
    }
    lt_watch_link(loop, &timer->base);
    *out_timer = timer;
    return 0;
}

int lt_timer_reset(lt_timer_t *timer, uint64_t timeout_ms, uint64_t repeat_ms)
{
    struct kevent change;
    uint64_t period_ms;

    if (timer == NULL || timer->base.loop == NULL || timeout_ms == 0u) {
        return -EINVAL;
    }
    period_ms = repeat_ms != 0u ? repeat_ms : timeout_ms;
    EV_SET(&change, (uintptr_t)timer->timer_id, EVFILT_TIMER,
           EV_ADD, 0, period_ms, &timer->base);
    if (kevent(timer->base.loop->kq, &change, 1, NULL, 0, NULL) < 0) {
        return lt_errno_result();
    }
    timer->timeout_ms = timeout_ms;
    timer->repeat_ms = repeat_ms;
    return 0;
}

void lt_timer_free(lt_timer_t *timer)
{
    if (timer == NULL) {
        return;
    }
    if (timer->base.loop != NULL) {
        struct kevent change;
        EV_SET(&change, (uintptr_t)timer->timer_id, EVFILT_TIMER, EV_DELETE, 0, 0, NULL);
        (void)kevent(timer->base.loop->kq, &change, 1, NULL, 0, NULL);
    }
    lt_watch_unlink(&timer->base);
    free(timer);
}

int lt_signal_new(lt_loop_t *loop, int signo, lt_signal_cb callback, void *user_data, lt_signal_t **out_signal)
{
    lt_signal_t *signal_watch;
    struct kevent change;

    if (loop == NULL || signo <= 0 || callback == NULL || out_signal == NULL) {
        return -EINVAL;
    }
    signal_watch = (lt_signal_t *)calloc(1u, sizeof(*signal_watch));
    if (signal_watch == NULL) {
        return -ENOMEM;
    }
    signal_watch->base.type = LT_WATCH_SIGNAL;
    signal_watch->base.fd = -1;
    signal_watch->base.loop = loop;
    signal_watch->signo = signo;
    signal_watch->callback = callback;
    signal_watch->user_data = user_data;

    /* On BSD/macOS kqueue delivers signals directly; the signal does not need
     * to be blocked first (unlike signalfd). We do block it so the default
     * disposition does not terminate the process between kevent returns. */
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, signo);
    (void)sigprocmask(SIG_BLOCK, &mask, NULL);

    EV_SET(&change, (uintptr_t)signo, EVFILT_SIGNAL, EV_ADD, 0, 0, &signal_watch->base);
    if (kevent(loop->kq, &change, 1, NULL, 0, NULL) < 0) {
        int rc = lt_errno_result();
        free(signal_watch);
        return rc;
    }
    lt_watch_link(loop, &signal_watch->base);
    *out_signal = signal_watch;
    return 0;
}

void lt_signal_free(lt_signal_t *signal_watch)
{
    if (signal_watch == NULL) {
        return;
    }
    if (signal_watch->base.loop != NULL) {
        struct kevent change;
        EV_SET(&change, (uintptr_t)signal_watch->signo, EVFILT_SIGNAL, EV_DELETE, 0, 0, NULL);
        (void)kevent(signal_watch->base.loop->kq, &change, 1, NULL, 0, NULL);
    }
    lt_watch_unlink(&signal_watch->base);
    free(signal_watch);
}

#endif /* __APPLE__ || __BSD__ */
