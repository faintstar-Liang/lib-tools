#include <tools/telnet.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

typedef enum lt_telnet_state {
    LT_TN_DATA = 0,
    LT_TN_IAC = 1,
    LT_TN_NEGOTIATE = 2,
    LT_TN_SB = 3,
    LT_TN_SB_IAC = 4
} lt_telnet_state_t;

struct lt_telnet {
    lt_telnet_state_t state;
    uint8_t pending_command;
    bool accept_echo;
    bool accept_sga;
};

int lt_telnet_new(lt_telnet_t **out_telnet)
{
    lt_telnet_t *telnet;

    if (out_telnet == NULL) {
        return -EINVAL;
    }
    telnet = (lt_telnet_t *)calloc(1u, sizeof(*telnet));
    if (telnet == NULL) {
        return -ENOMEM;
    }
    telnet->accept_echo = true;
    telnet->accept_sga = true;
    *out_telnet = telnet;
    return 0;
}

void lt_telnet_free(lt_telnet_t *telnet)
{
    free(telnet);
}

void lt_telnet_reset(lt_telnet_t *telnet)
{
    if (telnet == NULL) {
        return;
    }
    telnet->state = LT_TN_DATA;
    telnet->pending_command = 0u;
}

void lt_telnet_set_basic_policy(lt_telnet_t *telnet, bool accept_echo, bool accept_sga)
{
    if (telnet == NULL) {
        return;
    }
    telnet->accept_echo = accept_echo;
    telnet->accept_sga = accept_sga;
}

static bool lt_telnet_option_allowed(const lt_telnet_t *telnet, uint8_t option)
{
    if (option == LT_TELNET_OPT_ECHO) {
        return telnet->accept_echo;
    }
    if (option == LT_TELNET_OPT_SGA) {
        return telnet->accept_sga;
    }
    return false;
}

int lt_telnet_append_command(lt_buf_t *buf, uint8_t command, uint8_t option)
{
    unsigned char bytes[3];

    if (buf == NULL) {
        return -EINVAL;
    }
    bytes[0] = LT_TELNET_IAC;
    bytes[1] = command;
    bytes[2] = option;
    return lt_buf_append(buf, bytes, sizeof(bytes));
}

int lt_telnet_append_escaped(lt_buf_t *buf, const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t start = 0u;
    size_t i;
    int rc = 0;

    if (buf == NULL || (bytes == NULL && len > 0u)) {
        return -EINVAL;
    }
    for (i = 0u; i < len; i++) {
        if (bytes[i] == LT_TELNET_IAC) {
            rc = lt_buf_append(buf, bytes + start, i - start);
            rc = rc != 0 ? rc : lt_buf_append(buf, bytes + i, 1u);
            rc = rc != 0 ? rc : lt_buf_append(buf, bytes + i, 1u);
            if (rc != 0) {
                return rc;
            }
            start = i + 1u;
        }
    }
    return lt_buf_append(buf, bytes + start, len - start);
}

static int lt_telnet_reply_option(lt_telnet_t *telnet, uint8_t command, uint8_t option, lt_buf_t *reply)
{
    bool allowed = lt_telnet_option_allowed(telnet, option);
    uint8_t response;

    if (reply == NULL) {
        return 0;
    }
    switch (command) {
    case LT_TELNET_DO:
        response = allowed ? LT_TELNET_WILL : LT_TELNET_WONT;
        break;
    case LT_TELNET_DONT:
        response = LT_TELNET_WONT;
        break;
    case LT_TELNET_WILL:
        response = allowed ? LT_TELNET_DO : LT_TELNET_DONT;
        break;
    case LT_TELNET_WONT:
        response = LT_TELNET_DONT;
        break;
    default:
        return 0;
    }
    return lt_telnet_append_command(reply, response, option);
}

int lt_telnet_feed(lt_telnet_t *telnet, const void *input, size_t len,
                   lt_buf_t *payload, lt_buf_t *reply)
{
    const unsigned char *bytes = (const unsigned char *)input;
    size_t i;
    int rc;

    if (telnet == NULL || (bytes == NULL && len > 0u)) {
        return -EINVAL;
    }

    for (i = 0u; i < len; i++) {
        uint8_t b = bytes[i];

        switch (telnet->state) {
        case LT_TN_DATA:
            if (b == LT_TELNET_IAC) {
                telnet->state = LT_TN_IAC;
            } else if (payload != NULL) {
                rc = lt_buf_append(payload, &b, 1u);
                if (rc != 0) {
                    return rc;
                }
            }
            break;
        case LT_TN_IAC:
            if (b == LT_TELNET_IAC) {
                if (payload != NULL) {
                    rc = lt_buf_append(payload, &b, 1u);
                    if (rc != 0) {
                        return rc;
                    }
                }
                telnet->state = LT_TN_DATA;
            } else if (b == LT_TELNET_DO || b == LT_TELNET_DONT ||
                       b == LT_TELNET_WILL || b == LT_TELNET_WONT) {
                telnet->pending_command = b;
                telnet->state = LT_TN_NEGOTIATE;
            } else if (b == LT_TELNET_SB) {
                telnet->state = LT_TN_SB;
            } else {
                telnet->state = LT_TN_DATA;
            }
            break;
        case LT_TN_NEGOTIATE:
            rc = lt_telnet_reply_option(telnet, telnet->pending_command, b, reply);
            if (rc != 0) {
                return rc;
            }
            telnet->state = LT_TN_DATA;
            break;
        case LT_TN_SB:
            if (b == LT_TELNET_IAC) {
                telnet->state = LT_TN_SB_IAC;
            }
            break;
        case LT_TN_SB_IAC:
            if (b == LT_TELNET_SE) {
                telnet->state = LT_TN_DATA;
            } else if (b == LT_TELNET_IAC) {
                telnet->state = LT_TN_SB;
            } else {
                telnet->state = LT_TN_SB;
            }
            break;
        default:
            telnet->state = LT_TN_DATA;
            break;
        }
    }
    return 0;
}
