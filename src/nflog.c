#include <tools/nflog.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nfnetlink_log.h>
#include <linux/netlink.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef NFNL_SUBSYS_ULOG
#define NFNL_SUBSYS_ULOG 4
#endif

struct lt_nflog {
    int fd;
    uint16_t group;
};

static uint16_t lt_nflog_msg_type(uint16_t msg)
{
    return (uint16_t)((NFNL_SUBSYS_ULOG << 8) | msg);
}

static size_t lt_nflog_align(size_t len)
{
    return (len + 3u) & ~3u;
}

static int lt_nflog_send_config(lt_nflog_t *log, uint8_t command, uint32_t snaplen)
{
    unsigned char buffer[256];
    struct nlmsghdr *nlh = (struct nlmsghdr *)buffer;
    struct nfgenmsg *nfg;
    size_t offset;
    int rc;

    if (log == NULL) {
        return -EINVAL;
    }
    memset(buffer, 0, sizeof(buffer));
    nlh->nlmsg_type = lt_nflog_msg_type(NFULNL_MSG_CONFIG);
    nlh->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    nlh->nlmsg_seq = 1u;
    nfg = (struct nfgenmsg *)(buffer + sizeof(*nlh));
    nfg->nfgen_family = AF_UNSPEC;
    nfg->version = NFNETLINK_V0;
    nfg->res_id = htons(log->group);
    offset = sizeof(*nlh) + sizeof(*nfg);
    if (command != NFULNL_CFG_CMD_NONE) {
        struct nlattr *attr = (struct nlattr *)(buffer + offset);
        struct nfulnl_msg_config_cmd cmd;

        memset(&cmd, 0, sizeof(cmd));
        cmd.command = command;
        attr->nla_type = NFULA_CFG_CMD;
        attr->nla_len = (uint16_t)(sizeof(*attr) + sizeof(cmd));
        memcpy(buffer + offset + sizeof(*attr), &cmd, sizeof(cmd));
        offset += lt_nflog_align(attr->nla_len);
    }
    if (snaplen != 0u) {
        struct nlattr *attr = (struct nlattr *)(buffer + offset);
        struct nfulnl_msg_config_mode mode;

        memset(&mode, 0, sizeof(mode));
        mode.copy_mode = NFULNL_COPY_PACKET;
        mode.copy_range = htonl(snaplen);
        attr->nla_type = NFULA_CFG_MODE;
        attr->nla_len = (uint16_t)(sizeof(*attr) + sizeof(mode));
        memcpy(buffer + offset + sizeof(*attr), &mode, sizeof(mode));
        offset += lt_nflog_align(attr->nla_len);
    }
    nlh->nlmsg_len = (uint32_t)offset;
    do {
        rc = (int)send(log->fd, buffer, offset, 0);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        return -errno;
    }
    return 0;
}

int lt_nflog_open(uint16_t group, uint32_t snaplen, lt_nflog_t **out_log)
{
    lt_nflog_t *log;
    struct sockaddr_nl addr;
    int fd;
    int rc;

    if (out_log == NULL || group == 0u) {
        return -EINVAL;
    }
    *out_log = NULL;
    fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_NETFILTER);
    if (fd < 0) {
        return -errno;
    }
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        rc = -errno;
        close(fd);
        return rc;
    }
    log = (lt_nflog_t *)calloc(1u, sizeof(*log));
    if (log == NULL) {
        close(fd);
        return -ENOMEM;
    }
    log->fd = fd;
    log->group = group;
    rc = lt_nflog_send_config(log, NFULNL_CFG_CMD_BIND, 0u);
    if (rc == 0) {
        rc = lt_nflog_send_config(log, NFULNL_CFG_CMD_NONE, snaplen == 0u ? 192u : snaplen);
    }
    if (rc != 0) {
        lt_nflog_free(log);
        return rc;
    }
    *out_log = log;
    return 0;
}

void lt_nflog_free(lt_nflog_t *log)
{
    if (log == NULL) {
        return;
    }
    (void)lt_nflog_send_config(log, NFULNL_CFG_CMD_UNBIND, 0u);
    if (log->fd >= 0) {
        close(log->fd);
    }
    free(log);
}

int lt_nflog_fd(const lt_nflog_t *log)
{
    return log == NULL ? -1 : log->fd;
}

lt_packet_hook_t lt_nflog_hook_from_prefix(const char *prefix)
{
    if (prefix == NULL) {
        return LT_PACKET_HOOK_UNKNOWN;
    }
    if (strstr(prefix, "input") != NULL || strstr(prefix, "INPUT") != NULL) {
        return LT_PACKET_HOOK_INPUT;
    }
    if (strstr(prefix, "forward") != NULL || strstr(prefix, "FORWARD") != NULL) {
        return LT_PACKET_HOOK_FORWARD;
    }
    if (strstr(prefix, "output") != NULL || strstr(prefix, "OUTPUT") != NULL) {
        return LT_PACKET_HOOK_OUTPUT;
    }
    return LT_PACKET_HOOK_UNKNOWN;
}

lt_packet_stage_t lt_nflog_stage_from_prefix(const char *prefix)
{
    if (prefix == NULL) {
        return LT_PACKET_STAGE_UNKNOWN;
    }
    if (strstr(prefix, "post") != NULL || strstr(prefix, "POST") != NULL) {
        return LT_PACKET_STAGE_POST;
    }
    if (strstr(prefix, "pre") != NULL || strstr(prefix, "PRE") != NULL) {
        return LT_PACKET_STAGE_PRE;
    }
    return LT_PACKET_STAGE_UNKNOWN;
}

static int lt_nflog_parse_attrs(const unsigned char *attrs, size_t len, lt_nflog_packet_t *out)
{
    size_t offset = 0u;

    while (offset + sizeof(struct nlattr) <= len) {
        const struct nlattr *attr = (const struct nlattr *)(attrs + offset);
        const unsigned char *value = attrs + offset + sizeof(*attr);
        size_t attr_len;
        size_t value_len;

        if (attr->nla_len < sizeof(*attr) || offset + attr->nla_len > len) {
            break;
        }
        attr_len = attr->nla_len;
        value_len = attr_len - sizeof(*attr);
        switch (attr->nla_type & NLA_TYPE_MASK) {
        case NFULA_PACKET_HDR:
            if (value_len >= sizeof(struct nfulnl_msg_packet_hdr)) {
                const struct nfulnl_msg_packet_hdr *hdr =
                    (const struct nfulnl_msg_packet_hdr *)value;
                out->nf_hook = hdr->hook;
            }
            break;
        case NFULA_IFINDEX_INDEV:
            if (value_len >= sizeof(uint32_t)) {
                uint32_t tmp;
                memcpy(&tmp, value, sizeof(tmp));
                out->ifindex_in = (int)ntohl(tmp);
            }
            break;
        case NFULA_IFINDEX_OUTDEV:
            if (value_len >= sizeof(uint32_t)) {
                uint32_t tmp;
                memcpy(&tmp, value, sizeof(tmp));
                out->ifindex_out = (int)ntohl(tmp);
            }
            break;
        case NFULA_PREFIX:
            if (value_len > 0u) {
                size_t n = value_len;
                if (n >= sizeof(out->prefix)) {
                    n = sizeof(out->prefix) - 1u;
                }
                memcpy(out->prefix, value, n);
                out->prefix[n] = '\0';
            }
            break;
        case NFULA_PAYLOAD:
            if (value_len > 0u) {
                size_t n = value_len;
                if (n > sizeof(out->payload)) {
                    n = sizeof(out->payload);
                }
                memcpy(out->payload, value, n);
                out->payload_len = n;
            }
            break;
        default:
            break;
        }
        offset += lt_nflog_align(attr_len);
    }
    return 0;
}

int lt_nflog_parse_message(const void *data, size_t len, lt_nflog_packet_t *out_packet)
{
    const unsigned char *bytes = (const unsigned char *)data;
    const struct nlmsghdr *nlh;
    const struct nfgenmsg *nfg;
    size_t offset;
    int rc;

    if (data == NULL || out_packet == NULL || len < sizeof(*nlh) + sizeof(*nfg)) {
        return -EINVAL;
    }
    memset(out_packet, 0, sizeof(*out_packet));
    nlh = (const struct nlmsghdr *)bytes;
    if (nlh->nlmsg_len > len || nlh->nlmsg_len < sizeof(*nlh) + sizeof(*nfg)) {
        return -EINVAL;
    }
    if (nlh->nlmsg_type == NLMSG_ERROR) {
        return -EIO;
    }
    if (nlh->nlmsg_type != lt_nflog_msg_type(NFULNL_MSG_PACKET)) {
        return -ENOMSG;
    }
    nfg = (const struct nfgenmsg *)(bytes + sizeof(*nlh));
    out_packet->group = ntohs(nfg->res_id);
    offset = sizeof(*nlh) + sizeof(*nfg);
    rc = lt_nflog_parse_attrs(bytes + offset, nlh->nlmsg_len - offset, out_packet);
    if (rc != 0) {
        return rc;
    }
    out_packet->hook = lt_nflog_hook_from_prefix(out_packet->prefix);
    out_packet->stage = lt_nflog_stage_from_prefix(out_packet->prefix);
    if (out_packet->payload_len > 0u) {
        rc = lt_packet_classify_l3(out_packet->payload, out_packet->payload_len, &out_packet->info);
        if (rc != 0) {
            return rc;
        }
        out_packet->info.hook = out_packet->hook;
        out_packet->info.stage = out_packet->stage;
        out_packet->info.ifindex = out_packet->ifindex_in != 0 ? out_packet->ifindex_in : out_packet->ifindex_out;
        if (out_packet->ifindex_in != 0 && out_packet->ifindex_out == 0) {
            out_packet->info.direction = LT_PACKET_DIR_IN;
        } else if (out_packet->ifindex_out != 0 && out_packet->ifindex_in == 0) {
            out_packet->info.direction = LT_PACKET_DIR_OUT;
        }
    }
    return 0;
}

int lt_nflog_recv(lt_nflog_t *log, lt_nflog_packet_t *out_packet)
{
    unsigned char buffer[8192];
    ssize_t n;

    if (log == NULL || out_packet == NULL) {
        return -EINVAL;
    }
    do {
        n = recv(log->fd, buffer, sizeof(buffer), 0);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        return -errno;
    }
    if (n == 0) {
        return -EAGAIN;
    }
    return lt_nflog_parse_message(buffer, (size_t)n, out_packet);
}
