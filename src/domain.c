#include <tools/domain.h>

#include <ctype.h>
#include <errno.h>
#include <string.h>

int lt_domain_normalize(const char *input, char *out, size_t out_size)
{
    const char *start;
    const char *end;
    size_t out_pos = 0u;
    size_t label_len = 0u;
    bool last_dot = true;

    if (input == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    start = input;
    while (*start != '\0' && isspace((unsigned char)*start)) {
        start++;
    }
    end = start + strlen(start);
    while (end > start && isspace((unsigned char)end[-1])) {
        end--;
    }
    while (end > start && end[-1] == '.') {
        end--;
    }
    if (end <= start) {
        return -EINVAL;
    }
    for (; start < end; start++) {
        unsigned char c = (unsigned char)*start;
        if (c == '.') {
            if (last_dot || label_len == 0u || label_len > 63u) {
                return -EINVAL;
            }
            if (out_pos + 1u >= out_size) {
                return -ENOSPC;
            }
            out[out_pos++] = '.';
            label_len = 0u;
            last_dot = true;
            continue;
        }
        if (c >= 0x80u || !(isalnum(c) || c == '-' || c == '_')) {
            return -EINVAL;
        }
        if (label_len == 0u && c == '-') {
            return -EINVAL;
        }
        if (out_pos + 1u >= out_size) {
            return -ENOSPC;
        }
        out[out_pos++] = (char)tolower(c);
        label_len++;
        last_dot = false;
    }
    if (last_dot || label_len == 0u || label_len > 63u) {
        return -EINVAL;
    }
    if (out_pos > 253u) {
        return -EINVAL;
    }
    out[out_pos] = '\0';
    return 0;
}

bool lt_domain_is_suffix(const char *domain, const char *suffix)
{
    size_t dlen;
    size_t slen;

    if (domain == NULL || suffix == NULL) {
        return false;
    }
    dlen = strlen(domain);
    slen = strlen(suffix);
    if (slen == 0u || dlen < slen) {
        return false;
    }
    if (strcmp(domain + dlen - slen, suffix) != 0) {
        return false;
    }
    return dlen == slen || domain[dlen - slen - 1u] == '.';
}

bool lt_domain_is_subdomain(const char *domain, const char *suffix)
{
    size_t dlen;
    size_t slen;

    if (!lt_domain_is_suffix(domain, suffix)) {
        return false;
    }
    dlen = strlen(domain);
    slen = strlen(suffix);
    return dlen > slen && domain[dlen - slen - 1u] == '.';
}
