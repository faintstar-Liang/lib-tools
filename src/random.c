#include <tools/random.h>

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

static uint64_t lt_random_fallback_seed(void)
{
    struct timespec ts;
    uint64_t seed = (uint64_t)(uintptr_t)&ts;

    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
        seed ^= (uint64_t)ts.tv_sec * 1000000007ULL;
        seed ^= (uint64_t)ts.tv_nsec;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        seed ^= (uint64_t)ts.tv_sec * 6364136223846793005ULL;
        seed ^= (uint64_t)ts.tv_nsec << 17u;
    }
    seed ^= (uint64_t)getpid() << 32u;
    return seed == 0u ? 0x9e3779b97f4a7c15ULL : seed;
}

static uint64_t lt_random_xorshift64(uint64_t *state)
{
    uint64_t x = *state;

    x ^= x << 13u;
    x ^= x >> 7u;
    x ^= x << 17u;
    *state = x;
    return x;
}

int lt_random_bytes(void *out, size_t len)
{
    unsigned char *bytes = (unsigned char *)out;
    size_t offset = 0u;
    int fd;

    if (bytes == NULL && len > 0u) {
        return -EINVAL;
    }
    if (len == 0u) {
        return 0;
    }

    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        while (offset < len) {
            ssize_t n = read(fd, bytes + offset, len - offset);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            offset += (size_t)n;
        }
        close(fd);
        if (offset == len) {
            return 0;
        }
    }

    {
        uint64_t state = lt_random_fallback_seed();
        while (offset < len) {
            uint64_t value = lt_random_xorshift64(&state);
            size_t i;
            for (i = 0u; i < sizeof(value) && offset < len; i++) {
                bytes[offset++] = (unsigned char)(value >> (i * 8u));
            }
        }
    }
    return 0;
}

int lt_random_hex(char *out, size_t out_size, size_t byte_len)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char chunk[64];
    size_t written = 0u;
    size_t remaining = byte_len;
    int rc;

    if (out == NULL) {
        return -EINVAL;
    }
    if (byte_len > (((size_t)-1) - 1u) / 2u || out_size < byte_len * 2u + 1u) {
        return -ENOSPC;
    }

    while (remaining > 0u) {
        size_t n = remaining > sizeof(chunk) ? sizeof(chunk) : remaining;
        size_t i;

        rc = lt_random_bytes(chunk, n);
        if (rc != 0) {
            return rc;
        }
        for (i = 0u; i < n; i++) {
            out[written++] = hex[(chunk[i] >> 4u) & 0x0fu];
            out[written++] = hex[chunk[i] & 0x0fu];
        }
        remaining -= n;
    }
    out[written] = '\0';
    return 0;
}
