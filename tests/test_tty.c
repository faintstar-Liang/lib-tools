#include <tools/tty.h>

#include <pty.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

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
