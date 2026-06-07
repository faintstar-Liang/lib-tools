#include <tools/tty.h>

#include <errno.h>
#include <string.h>
#include <unistd.h>

void lt_tty_state_init(lt_tty_state_t *state)
{
    if (state != NULL) {
        memset(state, 0, sizeof(*state));
        state->fd = -1;
    }
}

int lt_tty_raw(int fd, lt_tty_state_t *state)
{
    struct termios raw;

    if (fd < 0 || state == NULL) {
        return -EINVAL;
    }
    if (tcgetattr(fd, &state->saved) != 0) {
        return -errno;
    }
    raw = state->saved;
    cfmakeraw(&raw);
    raw.c_cflag |= CLOCAL | CREAD;
    if (tcsetattr(fd, TCSAFLUSH, &raw) != 0) {
        return -errno;
    }
    state->fd = fd;
    state->active = true;
    return 0;
}

int lt_tty_restore(lt_tty_state_t *state)
{
    int rc;

    if (state == NULL) {
        return -EINVAL;
    }
    if (!state->active) {
        return 0;
    }
    rc = tcsetattr(state->fd, TCSAFLUSH, &state->saved);
    state->active = false;
    if (rc != 0) {
        return -errno;
    }
    return 0;
}
