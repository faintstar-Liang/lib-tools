#include <tools/hash.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static uint32_t lt_sha256_rotr(uint32_t value, unsigned bits)
{
    return (value >> bits) | (value << (32u - bits));
}

static uint32_t lt_sha256_load32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) | ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}

static void lt_sha256_store32(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)(value >> 24u);
    p[1] = (unsigned char)(value >> 16u);
    p[2] = (unsigned char)(value >> 8u);
    p[3] = (unsigned char)value;
}

static void lt_sha256_transform(lt_sha256_t *sha, const unsigned char block[64])
{
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    uint32_t w[64];
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;
    uint32_t e;
    uint32_t f;
    uint32_t g;
    uint32_t h;
    size_t i;

    for (i = 0u; i < 16u; i++) {
        w[i] = lt_sha256_load32(block + i * 4u);
    }
    for (i = 16u; i < 64u; i++) {
        uint32_t s0 = lt_sha256_rotr(w[i - 15u], 7u) ^ lt_sha256_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
        uint32_t s1 = lt_sha256_rotr(w[i - 2u], 17u) ^ lt_sha256_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    a = sha->state[0];
    b = sha->state[1];
    c = sha->state[2];
    d = sha->state[3];
    e = sha->state[4];
    f = sha->state[5];
    g = sha->state[6];
    h = sha->state[7];

    for (i = 0u; i < 64u; i++) {
        uint32_t s1 = lt_sha256_rotr(e, 6u) ^ lt_sha256_rotr(e, 11u) ^ lt_sha256_rotr(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + k[i] + w[i];
        uint32_t s0 = lt_sha256_rotr(a, 2u) ^ lt_sha256_rotr(a, 13u) ^ lt_sha256_rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    sha->state[0] += a;
    sha->state[1] += b;
    sha->state[2] += c;
    sha->state[3] += d;
    sha->state[4] += e;
    sha->state[5] += f;
    sha->state[6] += g;
    sha->state[7] += h;
}

void lt_sha256_init(lt_sha256_t *sha)
{
    if (sha == NULL) {
        return;
    }
    sha->state[0] = 0x6a09e667u;
    sha->state[1] = 0xbb67ae85u;
    sha->state[2] = 0x3c6ef372u;
    sha->state[3] = 0xa54ff53au;
    sha->state[4] = 0x510e527fu;
    sha->state[5] = 0x9b05688cu;
    sha->state[6] = 0x1f83d9abu;
    sha->state[7] = 0x5be0cd19u;
    sha->bit_len = 0u;
    sha->buffer_len = 0u;
}

void lt_sha256_update(lt_sha256_t *sha, const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t i;

    if (sha == NULL || (bytes == NULL && len > 0u)) {
        return;
    }
    for (i = 0u; i < len; i++) {
        sha->buffer[sha->buffer_len++] = bytes[i];
        if (sha->buffer_len == sizeof(sha->buffer)) {
            lt_sha256_transform(sha, sha->buffer);
            sha->bit_len += 512u;
            sha->buffer_len = 0u;
        }
    }
}

void lt_sha256_final(lt_sha256_t *sha, unsigned char digest[LT_SHA256_DIGEST_LEN])
{
    size_t i;
    uint64_t total_bits;

    if (sha == NULL || digest == NULL) {
        return;
    }
    total_bits = sha->bit_len + sha->buffer_len * 8u;
    sha->buffer[sha->buffer_len++] = 0x80u;
    if (sha->buffer_len > 56u) {
        while (sha->buffer_len < 64u) {
            sha->buffer[sha->buffer_len++] = 0u;
        }
        lt_sha256_transform(sha, sha->buffer);
        sha->buffer_len = 0u;
    }
    while (sha->buffer_len < 56u) {
        sha->buffer[sha->buffer_len++] = 0u;
    }
    for (i = 0u; i < 8u; i++) {
        sha->buffer[56u + i] = (unsigned char)(total_bits >> (56u - i * 8u));
    }
    lt_sha256_transform(sha, sha->buffer);
    for (i = 0u; i < 8u; i++) {
        lt_sha256_store32(digest + i * 4u, sha->state[i]);
    }
}

static void lt_sha256_to_hex(const unsigned char digest[LT_SHA256_DIGEST_LEN], char out_hex[LT_SHA256_HEX_LEN])
{
    static const char hex[] = "0123456789abcdef";
    size_t i;

    for (i = 0u; i < LT_SHA256_DIGEST_LEN; i++) {
        out_hex[i * 2u] = hex[(digest[i] >> 4u) & 0x0fu];
        out_hex[i * 2u + 1u] = hex[digest[i] & 0x0fu];
    }
    out_hex[LT_SHA256_HEX_LEN - 1u] = '\0';
}

int lt_sha256_hex(const void *data, size_t len, char out_hex[LT_SHA256_HEX_LEN])
{
    lt_sha256_t sha;
    unsigned char digest[LT_SHA256_DIGEST_LEN];

    if ((data == NULL && len > 0u) || out_hex == NULL) {
        return -EINVAL;
    }
    lt_sha256_init(&sha);
    lt_sha256_update(&sha, data, len);
    lt_sha256_final(&sha, digest);
    lt_sha256_to_hex(digest, out_hex);
    return 0;
}

int lt_sha256_file(const char *path, char out_hex[LT_SHA256_HEX_LEN])
{
    lt_sha256_t sha;
    unsigned char digest[LT_SHA256_DIGEST_LEN];
    unsigned char buf[16384];
    int fd;

    if (path == NULL || out_hex == NULL) {
        return -EINVAL;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    lt_sha256_init(&sha);
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            int rc;
            if (errno == EINTR) {
                continue;
            }
            rc = -errno;
            close(fd);
            return rc;
        }
        if (n == 0) {
            break;
        }
        lt_sha256_update(&sha, buf, (size_t)n);
    }
    close(fd);
    lt_sha256_final(&sha, digest);
    lt_sha256_to_hex(digest, out_hex);
    return 0;
}
