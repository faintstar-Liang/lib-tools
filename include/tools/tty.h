#ifndef LT_TTY_H
#define LT_TTY_H

#include <stdbool.h>
#include <termios.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_tty_state {
    int fd;
    bool active;
    struct termios saved;
} lt_tty_state_t;

LT_API void lt_tty_state_init(lt_tty_state_t *state);
LT_API int lt_tty_raw(int fd, lt_tty_state_t *state);
LT_API int lt_tty_restore(lt_tty_state_t *state);

#ifdef __cplusplus
}
#endif

#endif
