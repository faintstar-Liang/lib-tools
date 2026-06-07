#include <tools/hash.h>

#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char hex[LT_SHA256_HEX_LEN];
    lt_sha256_t sha;
    unsigned char digest[LT_SHA256_DIGEST_LEN];
    char path[] = "/tmp/libtools-hash-XXXXXX";
    int fd;

    CHECK(lt_sha256_hex("", 0u, hex) == 0);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    CHECK(lt_sha256_hex("abc", 3u, hex) == 0);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    lt_sha256_init(&sha);
    lt_sha256_update(&sha, "a", 1u);
    lt_sha256_update(&sha, "bc", 2u);
    lt_sha256_final(&sha, digest);
    CHECK(digest[0] == 0xbau && digest[31] == 0xadu);
    fd = mkstemp(path);
    CHECK(fd >= 0);
    CHECK(write(fd, "abc", 3u) == 3);
    close(fd);
    CHECK(lt_sha256_file(path, hex) == 0);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    unlink(path);
    return 0;
}
