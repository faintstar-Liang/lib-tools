#include <tools/tty.h>

#include <string.h>
#include <termios.h>
#include <unistd.h>

#ifdef __linux__
#include <pty.h>
#endif

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

#ifdef __linux__
int main(void)
{
    int master = -1;
    int slave = -1;
    lt_tty_state_t state;
    struct termios raw;

    CHECK(openpty(&master, &slave, NULL, NULL, NULL) == 0);
    lt_tty_state_init(&state);
    CHECK(lt_tty_raw(slave, &state) == 0);
    CHECK(tcgetattr(slave, &raw) == 0);
    CHECK((raw.c_lflag & ICANON) == 0);
    CHECK(lt_tty_restore(&state) == 0);
    CHECK(lt_tty_restore(&state) == 0);
    close(slave);
    close(master);
    return 0;
}
#else
/* openpty() live PTY test is Linux-only; off Linux skip (77 = CTest SKIP). */
int main(void)
{
    return 77;
}
#endif
