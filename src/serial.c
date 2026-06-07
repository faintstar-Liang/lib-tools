#include <tools/serial.h>

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/serial.h>
#endif

struct lt_serial {
    int fd;
    bool owns_fd;
    char path[LT_SERIAL_PATH_MAX];
    lt_serial_config_t config;
};

static int lt_serial_copy_path(char *out, size_t out_size, const char *path)
{
    if (out == NULL || out_size == 0u || path == NULL || path[0] == '\0') {
        return -EINVAL;
    }
    if (snprintf(out, out_size, "%s", path) >= (int)out_size) {
        return -ENOSPC;
    }
    return 0;
}

void lt_serial_config_default(lt_serial_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->baud = 115200;
    config->data_bits = 8;
    config->parity = LT_SERIAL_PARITY_NONE;
    config->stop_bits = 1;
    config->flow = LT_SERIAL_FLOW_NONE;
    config->nonblock = true;
    config->exclusive = true;
    config->clocal = true;
    config->hupcl = false;
}

static int lt_serial_speed_from_baud(int baud, speed_t *out_speed)
{
    if (out_speed == NULL) {
        return -EINVAL;
    }
    switch (baud) {
    case 0:
        *out_speed = B0;
        return 0;
    case 50:
        *out_speed = B50;
        return 0;
    case 75:
        *out_speed = B75;
        return 0;
    case 110:
        *out_speed = B110;
        return 0;
    case 134:
        *out_speed = B134;
        return 0;
    case 150:
        *out_speed = B150;
        return 0;
    case 200:
        *out_speed = B200;
        return 0;
    case 300:
        *out_speed = B300;
        return 0;
    case 600:
        *out_speed = B600;
        return 0;
    case 1200:
        *out_speed = B1200;
        return 0;
    case 1800:
        *out_speed = B1800;
        return 0;
    case 2400:
        *out_speed = B2400;
        return 0;
    case 4800:
        *out_speed = B4800;
        return 0;
    case 9600:
        *out_speed = B9600;
        return 0;
    case 19200:
        *out_speed = B19200;
        return 0;
    case 38400:
        *out_speed = B38400;
        return 0;
#ifdef B57600
    case 57600:
        *out_speed = B57600;
        return 0;
#endif
#ifdef B115200
    case 115200:
        *out_speed = B115200;
        return 0;
#endif
#ifdef B230400
    case 230400:
        *out_speed = B230400;
        return 0;
#endif
#ifdef B460800
    case 460800:
        *out_speed = B460800;
        return 0;
#endif
#ifdef B500000
    case 500000:
        *out_speed = B500000;
        return 0;
#endif
#ifdef B576000
    case 576000:
        *out_speed = B576000;
        return 0;
#endif
#ifdef B921600
    case 921600:
        *out_speed = B921600;
        return 0;
#endif
#ifdef B1000000
    case 1000000:
        *out_speed = B1000000;
        return 0;
#endif
#ifdef B1152000
    case 1152000:
        *out_speed = B1152000;
        return 0;
#endif
#ifdef B1500000
    case 1500000:
        *out_speed = B1500000;
        return 0;
#endif
#ifdef B2000000
    case 2000000:
        *out_speed = B2000000;
        return 0;
#endif
#ifdef B2500000
    case 2500000:
        *out_speed = B2500000;
        return 0;
#endif
#ifdef B3000000
    case 3000000:
        *out_speed = B3000000;
        return 0;
#endif
#ifdef B3500000
    case 3500000:
        *out_speed = B3500000;
        return 0;
#endif
#ifdef B4000000
    case 4000000:
        *out_speed = B4000000;
        return 0;
#endif
    default:
        return -ENOTSUP;
    }
}

static int lt_serial_validate_config(const lt_serial_config_t *config)
{
    if (config == NULL || config->baud < 0 ||
        config->data_bits < 5 || config->data_bits > 8 ||
        (config->stop_bits != 1 && config->stop_bits != 2) ||
        config->parity < LT_SERIAL_PARITY_NONE || config->parity > LT_SERIAL_PARITY_SPACE ||
        config->flow < LT_SERIAL_FLOW_NONE || config->flow > LT_SERIAL_FLOW_BOTH) {
        return -EINVAL;
    }
    return 0;
}

static int lt_serial_apply_termios(int fd, const lt_serial_config_t *config)
{
    struct termios tio;
    speed_t speed;
    int rc;

    rc = lt_serial_validate_config(config);
    if (rc != 0) {
        return rc;
    }
    rc = lt_serial_speed_from_baud(config->baud, &speed);
    if (rc != 0) {
        return rc;
    }
    if (tcgetattr(fd, &tio) != 0) {
        return -errno;
    }

    cfmakeraw(&tio);
    tio.c_cflag &= ~(CSIZE | CSTOPB | PARENB | PARODD);
#ifdef CMSPAR
    tio.c_cflag &= ~CMSPAR;
#endif
#ifdef CRTSCTS
    tio.c_cflag &= ~CRTSCTS;
#endif
    tio.c_iflag &= ~(IXON | IXOFF | IXANY);

    switch (config->data_bits) {
    case 5:
        tio.c_cflag |= CS5;
        break;
    case 6:
        tio.c_cflag |= CS6;
        break;
    case 7:
        tio.c_cflag |= CS7;
        break;
    default:
        tio.c_cflag |= CS8;
        break;
    }
    if (config->stop_bits == 2) {
        tio.c_cflag |= CSTOPB;
    }

    switch (config->parity) {
    case LT_SERIAL_PARITY_NONE:
        break;
    case LT_SERIAL_PARITY_EVEN:
        tio.c_cflag |= PARENB;
        break;
    case LT_SERIAL_PARITY_ODD:
        tio.c_cflag |= PARENB | PARODD;
        break;
    case LT_SERIAL_PARITY_MARK:
#ifdef CMSPAR
        tio.c_cflag |= PARENB | PARODD | CMSPAR;
        break;
#else
        return -ENOTSUP;
#endif
    case LT_SERIAL_PARITY_SPACE:
#ifdef CMSPAR
        tio.c_cflag |= PARENB | CMSPAR;
        break;
#else
        return -ENOTSUP;
#endif
    default:
        return -EINVAL;
    }

    if (config->flow == LT_SERIAL_FLOW_RTSCTS || config->flow == LT_SERIAL_FLOW_BOTH) {
#ifdef CRTSCTS
        tio.c_cflag |= CRTSCTS;
#else
        return -ENOTSUP;
#endif
    }
    if (config->flow == LT_SERIAL_FLOW_XONXOFF || config->flow == LT_SERIAL_FLOW_BOTH) {
        tio.c_iflag |= IXON | IXOFF;
    }
    tio.c_cflag |= CREAD;
    if (config->clocal) {
        tio.c_cflag |= CLOCAL;
    } else {
        tio.c_cflag &= ~CLOCAL;
    }
    if (config->hupcl) {
        tio.c_cflag |= HUPCL;
    } else {
        tio.c_cflag &= ~HUPCL;
    }
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;

    if (cfsetispeed(&tio, speed) != 0 || cfsetospeed(&tio, speed) != 0) {
        return -errno;
    }
    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        return -errno;
    }
    return 0;
}

int lt_serial_open(const char *path, const lt_serial_config_t *config, lt_serial_t **out_serial)
{
    lt_serial_config_t effective;
    int fd;
    int rc;

    if (path == NULL || out_serial == NULL) {
        return -EINVAL;
    }
    if (config == NULL) {
        lt_serial_config_default(&effective);
    } else {
        effective = *config;
    }
    rc = lt_serial_validate_config(&effective);
    if (rc != 0) {
        return rc;
    }
    fd = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC | (effective.nonblock ? O_NONBLOCK : 0));
    if (fd < 0) {
        return -errno;
    }
    rc = lt_serial_from_fd(fd, path, &effective, true, out_serial);
    if (rc != 0) {
        close(fd);
    }
    return rc;
}

int lt_serial_from_fd(int fd, const char *path, const lt_serial_config_t *config,
                      bool owns_fd, lt_serial_t **out_serial)
{
    lt_serial_t *serial;
    lt_serial_config_t effective;
    int rc;

    if (fd < 0 || out_serial == NULL) {
        return -EINVAL;
    }
    if (config == NULL) {
        lt_serial_config_default(&effective);
    } else {
        effective = *config;
    }
    rc = lt_serial_apply_termios(fd, &effective);
    if (rc != 0) {
        return rc;
    }
    if (effective.exclusive && ioctl(fd, TIOCEXCL) != 0) {
        return -errno;
    }
    serial = (lt_serial_t *)calloc(1u, sizeof(*serial));
    if (serial == NULL) {
        return -ENOMEM;
    }
    serial->fd = fd;
    serial->owns_fd = owns_fd;
    serial->config = effective;
    if (path != NULL) {
        rc = lt_serial_copy_path(serial->path, sizeof(serial->path), path);
        if (rc != 0) {
            free(serial);
            return rc;
        }
    }
    *out_serial = serial;
    return 0;
}

void lt_serial_free(lt_serial_t *serial)
{
    if (serial == NULL) {
        return;
    }
    if (serial->fd >= 0) {
        (void)ioctl(serial->fd, TIOCNXCL);
        if (serial->owns_fd) {
            close(serial->fd);
        }
    }
    free(serial);
}

int lt_serial_fd(const lt_serial_t *serial)
{
    return serial == NULL ? -1 : serial->fd;
}

const char *lt_serial_path(const lt_serial_t *serial)
{
    return serial == NULL ? "" : serial->path;
}

int lt_serial_configure(lt_serial_t *serial, const lt_serial_config_t *config)
{
    int rc;

    if (serial == NULL || config == NULL) {
        return -EINVAL;
    }
    rc = lt_serial_apply_termios(serial->fd, config);
    if (rc != 0) {
        return rc;
    }
    rc = lt_serial_set_nonblock(serial, config->nonblock);
    if (rc != 0) {
        return rc;
    }
    serial->config = *config;
    return 0;
}

int lt_serial_get_config(const lt_serial_t *serial, lt_serial_config_t *out_config)
{
    if (serial == NULL || out_config == NULL) {
        return -EINVAL;
    }
    *out_config = serial->config;
    return 0;
}

int lt_serial_set_nonblock(lt_serial_t *serial, bool nonblock)
{
    int flags;

    if (serial == NULL) {
        return -EINVAL;
    }
    flags = fcntl(serial->fd, F_GETFL, 0);
    if (flags < 0) {
        return -errno;
    }
    if (nonblock) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    if (fcntl(serial->fd, F_SETFL, flags) != 0) {
        return -errno;
    }
    serial->config.nonblock = nonblock;
    return 0;
}

int lt_serial_flush(lt_serial_t *serial, bool input, bool output)
{
    int queue;

    if (serial == NULL || (!input && !output)) {
        return -EINVAL;
    }
    if (input && output) {
        queue = TCIOFLUSH;
    } else if (input) {
        queue = TCIFLUSH;
    } else {
        queue = TCOFLUSH;
    }
    if (tcflush(serial->fd, queue) != 0) {
        return -errno;
    }
    return 0;
}

int lt_serial_drain(lt_serial_t *serial)
{
    if (serial == NULL) {
        return -EINVAL;
    }
    if (tcdrain(serial->fd) != 0) {
        return -errno;
    }
    return 0;
}

int lt_serial_send_break(lt_serial_t *serial, int duration_ms)
{
    int duration = 0;

    if (serial == NULL) {
        return -EINVAL;
    }
    if (duration_ms > 0) {
        duration = duration_ms / 250;
        if (duration == 0) {
            duration = 1;
        }
    }
    if (tcsendbreak(serial->fd, duration) != 0) {
        return -errno;
    }
    return 0;
}

static void lt_serial_lines_from_bits(int bits, lt_serial_modem_lines_t *out_lines)
{
    memset(out_lines, 0, sizeof(*out_lines));
#ifdef TIOCM_DTR
    out_lines->dtr = (bits & TIOCM_DTR) != 0;
#endif
#ifdef TIOCM_RTS
    out_lines->rts = (bits & TIOCM_RTS) != 0;
#endif
#ifdef TIOCM_CTS
    out_lines->cts = (bits & TIOCM_CTS) != 0;
#endif
#ifdef TIOCM_DSR
    out_lines->dsr = (bits & TIOCM_DSR) != 0;
#endif
#ifdef TIOCM_CAR
    out_lines->dcd = (bits & TIOCM_CAR) != 0;
#endif
#ifdef TIOCM_RNG
    out_lines->ri = (bits & TIOCM_RNG) != 0;
#endif
}

int lt_serial_get_modem_lines(lt_serial_t *serial, lt_serial_modem_lines_t *out_lines)
{
    int bits;

    if (serial == NULL || out_lines == NULL) {
        return -EINVAL;
    }
    if (ioctl(serial->fd, TIOCMGET, &bits) != 0) {
        return -errno;
    }
    lt_serial_lines_from_bits(bits, out_lines);
    return 0;
}

static int lt_serial_set_line(lt_serial_t *serial, int bit, bool enabled)
{
    int bits = bit;

    if (serial == NULL) {
        return -EINVAL;
    }
    if (ioctl(serial->fd, enabled ? TIOCMBIS : TIOCMBIC, &bits) != 0) {
        return -errno;
    }
    return 0;
}

int lt_serial_set_dtr(lt_serial_t *serial, bool enabled)
{
#ifdef TIOCM_DTR
    return lt_serial_set_line(serial, TIOCM_DTR, enabled);
#else
    (void)serial;
    (void)enabled;
    return -ENOTSUP;
#endif
}

int lt_serial_set_rts(lt_serial_t *serial, bool enabled)
{
#ifdef TIOCM_RTS
    return lt_serial_set_line(serial, TIOCM_RTS, enabled);
#else
    (void)serial;
    (void)enabled;
    return -ENOTSUP;
#endif
}

int lt_serial_set_rs485(lt_serial_t *serial, const lt_serial_rs485_t *config)
{
#if defined(__linux__) && defined(TIOCSRS485) && defined(SER_RS485_ENABLED)
    struct serial_rs485 rs485;

    if (serial == NULL || config == NULL) {
        return -EINVAL;
    }
    memset(&rs485, 0, sizeof(rs485));
    if (config->enabled) {
        rs485.flags |= SER_RS485_ENABLED;
    }
#ifdef SER_RS485_RTS_ON_SEND
    if (config->rts_on_send) {
        rs485.flags |= SER_RS485_RTS_ON_SEND;
    }
#endif
#ifdef SER_RS485_RTS_AFTER_SEND
    if (config->rts_after_send) {
        rs485.flags |= SER_RS485_RTS_AFTER_SEND;
    }
#endif
    rs485.delay_rts_before_send = config->delay_before_send_ms;
    rs485.delay_rts_after_send = config->delay_after_send_ms;
    if (ioctl(serial->fd, TIOCSRS485, &rs485) != 0) {
        return -errno;
    }
    return 0;
#else
    (void)serial;
    (void)config;
    return -ENOTSUP;
#endif
}

int lt_serial_get_rs485(lt_serial_t *serial, lt_serial_rs485_t *out_config)
{
#if defined(__linux__) && defined(TIOCGRS485) && defined(SER_RS485_ENABLED)
    struct serial_rs485 rs485;

    if (serial == NULL || out_config == NULL) {
        return -EINVAL;
    }
    memset(&rs485, 0, sizeof(rs485));
    if (ioctl(serial->fd, TIOCGRS485, &rs485) != 0) {
        return -errno;
    }
    memset(out_config, 0, sizeof(*out_config));
    out_config->enabled = (rs485.flags & SER_RS485_ENABLED) != 0;
#ifdef SER_RS485_RTS_ON_SEND
    out_config->rts_on_send = (rs485.flags & SER_RS485_RTS_ON_SEND) != 0;
#endif
#ifdef SER_RS485_RTS_AFTER_SEND
    out_config->rts_after_send = (rs485.flags & SER_RS485_RTS_AFTER_SEND) != 0;
#endif
    out_config->delay_before_send_ms = rs485.delay_rts_before_send;
    out_config->delay_after_send_ms = rs485.delay_rts_after_send;
    return 0;
#else
    (void)serial;
    (void)out_config;
    return -ENOTSUP;
#endif
}

static int lt_serial_append_glob(char paths[][LT_SERIAL_PATH_MAX], size_t max_paths,
                                 size_t *count, const char *pattern)
{
    glob_t matches;
    size_t i;
    int rc;

    memset(&matches, 0, sizeof(matches));
    rc = glob(pattern, 0, NULL, &matches);
    if (rc == GLOB_NOMATCH) {
        globfree(&matches);
        return 0;
    }
    if (rc != 0) {
        globfree(&matches);
        return -EINVAL;
    }
    for (i = 0u; i < matches.gl_pathc; i++) {
        size_t j;
        bool duplicate = false;

        for (j = 0u; j < *count; j++) {
            if (strcmp(paths[j], matches.gl_pathv[i]) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        if (*count >= max_paths) {
            globfree(&matches);
            return -ENOSPC;
        }
        rc = lt_serial_copy_path(paths[*count], LT_SERIAL_PATH_MAX, matches.gl_pathv[i]);
        if (rc != 0) {
            globfree(&matches);
            return rc;
        }
        (*count)++;
    }
    globfree(&matches);
    return 0;
}

int lt_serial_list(char paths[][LT_SERIAL_PATH_MAX], size_t max_paths, size_t *out_count)
{
    static const char *patterns[] = {
        "/dev/ttyUSB*",
        "/dev/ttyACM*",
        "/dev/ttyS*",
        "/dev/ttyAMA*",
        "/dev/ttyTHS*"
    };
    size_t count = 0u;
    size_t i;
    int rc;

    if (out_count == NULL || (max_paths > 0u && paths == NULL)) {
        return -EINVAL;
    }
    for (i = 0u; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
        rc = lt_serial_append_glob(paths, max_paths, &count, patterns[i]);
        if (rc != 0 && rc != -ENOSPC) {
            return rc;
        }
        if (rc == -ENOSPC) {
            break;
        }
    }
    *out_count = count;
    return count >= max_paths && max_paths > 0u ? -ENOSPC : 0;
}

const char *lt_serial_parity_name(lt_serial_parity_t parity)
{
    switch (parity) {
    case LT_SERIAL_PARITY_NONE:
        return "none";
    case LT_SERIAL_PARITY_EVEN:
        return "even";
    case LT_SERIAL_PARITY_ODD:
        return "odd";
    case LT_SERIAL_PARITY_MARK:
        return "mark";
    case LT_SERIAL_PARITY_SPACE:
        return "space";
    default:
        return "unknown";
    }
}

const char *lt_serial_flow_name(lt_serial_flow_t flow)
{
    switch (flow) {
    case LT_SERIAL_FLOW_NONE:
        return "none";
    case LT_SERIAL_FLOW_RTSCTS:
        return "rtscts";
    case LT_SERIAL_FLOW_XONXOFF:
        return "xonxoff";
    case LT_SERIAL_FLOW_BOTH:
        return "both";
    default:
        return "unknown";
    }
}

int lt_serial_parse_parity(const char *text, lt_serial_parity_t *out_parity)
{
    if (text == NULL || out_parity == NULL) {
        return -EINVAL;
    }
    if (strcasecmp(text, "none") == 0 || strcasecmp(text, "n") == 0) {
        *out_parity = LT_SERIAL_PARITY_NONE;
    } else if (strcasecmp(text, "even") == 0 || strcasecmp(text, "e") == 0) {
        *out_parity = LT_SERIAL_PARITY_EVEN;
    } else if (strcasecmp(text, "odd") == 0 || strcasecmp(text, "o") == 0) {
        *out_parity = LT_SERIAL_PARITY_ODD;
    } else if (strcasecmp(text, "mark") == 0 || strcasecmp(text, "m") == 0) {
        *out_parity = LT_SERIAL_PARITY_MARK;
    } else if (strcasecmp(text, "space") == 0 || strcasecmp(text, "s") == 0) {
        *out_parity = LT_SERIAL_PARITY_SPACE;
    } else {
        return -EINVAL;
    }
    return 0;
}

int lt_serial_parse_flow(const char *text, lt_serial_flow_t *out_flow)
{
    if (text == NULL || out_flow == NULL) {
        return -EINVAL;
    }
    if (strcasecmp(text, "none") == 0 || strcasecmp(text, "off") == 0) {
        *out_flow = LT_SERIAL_FLOW_NONE;
    } else if (strcasecmp(text, "rtscts") == 0 || strcasecmp(text, "hw") == 0 ||
               strcasecmp(text, "hardware") == 0) {
        *out_flow = LT_SERIAL_FLOW_RTSCTS;
    } else if (strcasecmp(text, "xonxoff") == 0 || strcasecmp(text, "sw") == 0 ||
               strcasecmp(text, "software") == 0) {
        *out_flow = LT_SERIAL_FLOW_XONXOFF;
    } else if (strcasecmp(text, "both") == 0) {
        *out_flow = LT_SERIAL_FLOW_BOTH;
    } else {
        return -EINVAL;
    }
    return 0;
}
