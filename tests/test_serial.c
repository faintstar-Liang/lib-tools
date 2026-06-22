#include <tools/serial.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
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
    char name[LT_SERIAL_PATH_MAX];
    lt_serial_config_t config;
    lt_serial_config_t got;
    lt_serial_t *serial = NULL;
    char buf[16];
    ssize_t n;

    CHECK(openpty(&master, &slave, name, NULL, NULL) == 0);
    close(slave);
    lt_serial_config_default(&config);
    config.exclusive = false;
    CHECK(lt_serial_open(name, &config, &serial) == 0);
    CHECK(lt_serial_fd(serial) >= 0);
    CHECK(strcmp(lt_serial_path(serial), name) == 0);
    CHECK(lt_serial_get_config(serial, &got) == 0);
    CHECK(got.baud == 115200);
    CHECK(got.data_bits == 8);
    CHECK(got.parity == LT_SERIAL_PARITY_NONE);
    CHECK(lt_serial_parse_parity("even", &got.parity) == 0);
    CHECK(got.parity == LT_SERIAL_PARITY_EVEN);
    CHECK(lt_serial_parse_flow("rtscts", &got.flow) == 0);
    CHECK(got.flow == LT_SERIAL_FLOW_RTSCTS);
    CHECK(write(master, "abc", 3u) == 3);
    n = read(lt_serial_fd(serial), buf, sizeof(buf));
    CHECK(n == 3);
    CHECK(memcmp(buf, "abc", 3u) == 0);
    CHECK(write(lt_serial_fd(serial), "xy", 2u) == 2);
    n = read(master, buf, sizeof(buf));
    CHECK(n == 2);
    CHECK(memcmp(buf, "xy", 2u) == 0);
    CHECK(lt_serial_flush(serial, true, true) == 0);
    CHECK(lt_serial_drain(serial) == 0);
    CHECK(lt_serial_set_nonblock(serial, true) == 0);
    lt_serial_free(serial);
    close(master);
    return 0;
}
#else
/* openpty() and the Linux PTY pair layout differ on BSD/macOS; skip the live
 * serial loopback test off Linux (the serial API itself compiles everywhere
 * via POSIX termios). 77 is CTest's SKIP return code. */
int main(void)
{
    return 77;
}
#endif
