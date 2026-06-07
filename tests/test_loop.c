#include <tools/loop.h>

#include <signal.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

typedef struct loop_state {
    int count;
    int read_fd;
    int failed;
} loop_state_t;

static void timer_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    loop_state_t *state = (loop_state_t *)user_data;

    (void)timer;
    state->count++;
    lt_loop_stop(loop);
}

static void fd_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    loop_state_t *state = (loop_state_t *)user_data;
    char byte;

    (void)watch;
    (void)events;
    if (fd != state->read_fd || read(fd, &byte, 1u) != 1) {
        state->failed = 1;
        lt_loop_stop(loop);
        return;
    }
    state->count++;
    lt_loop_stop(loop);
}

static void signal_cb(lt_loop_t *loop, lt_signal_t *signal_watch, int signo, void *user_data)
{
    loop_state_t *state = (loop_state_t *)user_data;

    (void)signal_watch;
    if (signo != SIGUSR1) {
        state->failed = 1;
        lt_loop_stop(loop);
        return;
    }
    state->count++;
    lt_loop_stop(loop);
}

static int test_timer(void)
{
    lt_loop_t *loop = NULL;
    lt_timer_t *timer = NULL;
    loop_state_t state = {0};

    CHECK(lt_loop_new(&loop) == 0);
    CHECK(lt_timer_new(loop, 10u, 0u, timer_cb, &state, &timer) == 0);
    CHECK(lt_loop_run(loop) == 0);
    CHECK(state.count == 1);
    lt_timer_free(timer);
    lt_loop_free(loop);
    return 0;
}

static int test_fd(void)
{
    int pipe_fds[2];
    lt_loop_t *loop = NULL;
    lt_fd_t *watch = NULL;
    loop_state_t state = {0};
    char byte = 'x';

    CHECK(pipe(pipe_fds) == 0);
    state.read_fd = pipe_fds[0];
    CHECK(write(pipe_fds[1], &byte, 1u) == 1);
    CHECK(lt_loop_new(&loop) == 0);
    CHECK(lt_fd_watch(loop, pipe_fds[0], LT_FD_READABLE, fd_cb, &state, &watch) == 0);
    CHECK(lt_loop_run(loop) == 0);
    CHECK(state.count == 1);
    CHECK(state.failed == 0);
    lt_fd_free(watch);
    lt_loop_free(loop);
    close(pipe_fds[0]);
    close(pipe_fds[1]);
    return 0;
}

static int test_signal(void)
{
    lt_loop_t *loop = NULL;
    lt_signal_t *watch = NULL;
    loop_state_t state = {0};

    CHECK(lt_loop_new(&loop) == 0);
    CHECK(lt_signal_new(loop, SIGUSR1, signal_cb, &state, &watch) == 0);
    CHECK(kill(getpid(), SIGUSR1) == 0);
    CHECK(lt_loop_run(loop) == 0);
    CHECK(state.count == 1);
    CHECK(state.failed == 0);
    lt_signal_free(watch);
    lt_loop_free(loop);
    return 0;
}

int main(void)
{
    CHECK(test_timer() == 0);
    CHECK(test_fd() == 0);
    CHECK(test_signal() == 0);
    return 0;
}
