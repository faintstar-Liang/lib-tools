#include <tools/file.h>
#include <tools/hash.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char root[LT_FILE_PATH_MAX] = "/tmp/libtools-file-XXXXXX";
    char joined[LT_FILE_PATH_MAX];
    lt_file_info_t info;
    lt_file_info_t entries[8];
    size_t count = 0u;
    int fd;
    char buf[8] = "";
    char link_path[LT_FILE_PATH_MAX];
    char outside[LT_FILE_PATH_MAX] = "/tmp/libtools-file-outside-XXXXXX";
    char outside_file[LT_FILE_PATH_MAX];

    CHECK(mkdtemp(root) != NULL);
    CHECK(mkdtemp(outside) != NULL);
    /* On macOS /tmp is a symlink to /private/tmp, so canonicalize the temp
     * directory paths before comparing them against join_root output. */
    {
        char *real_root = realpath(root, NULL);
        char *real_outside = realpath(outside, NULL);
        CHECK(real_root != NULL && real_outside != NULL);
        snprintf(root, sizeof(root), "%s", real_root);
        snprintf(outside, sizeof(outside), "%s", real_outside);
        free(real_root);
        free(real_outside);
    }
    CHECK(lt_file_join_root(root, "dir/file.txt", joined, sizeof(joined)) == 0);
    CHECK(strstr(joined, root) == joined);
    CHECK(lt_file_join_root(root, "../bad", joined, sizeof(joined)) != 0);
    CHECK(lt_file_atomic_write(root, "dir/file.txt", "hello", 5u, 0644) == 0);
    CHECK(lt_file_atomic_write(outside, "leak.txt", "leak", 4u, 0644) == 0);
    CHECK(lt_file_stat_under(root, "dir/file.txt", &info) == 0);
    CHECK(info.is_regular);
    CHECK(info.size == 5u);
    CHECK(lt_file_open_under(root, "dir/file.txt", O_RDONLY, 0, &fd) == 0);
    CHECK(read(fd, buf, sizeof(buf)) == 5);
    CHECK(strcmp(buf, "hello") == 0);
    close(fd);
    CHECK(lt_file_list(root, "dir", entries, sizeof(entries) / sizeof(entries[0]), &count) == 0);
    CHECK(count == 1u);
    CHECK(strcmp(entries[0].name, "file.txt") == 0);
    CHECK(snprintf(link_path, sizeof(link_path), "%s/dir/link", root) < (int)sizeof(link_path));
    CHECK(symlink("/etc/passwd", link_path) == 0);
    CHECK(lt_file_open_under(root, "dir/link", O_RDONLY, 0, &fd) != 0);
    (void)unlink(link_path);
    CHECK(snprintf(link_path, sizeof(link_path), "%s/dir/linkdir", root) < (int)sizeof(link_path));
    CHECK(symlink(outside, link_path) == 0);
    CHECK(lt_file_stat_under(root, "dir/linkdir/leak.txt", &info) == -ELOOP);
    CHECK(lt_file_open_under(root, "dir/linkdir/leak.txt", O_RDONLY, 0, &fd) == -ELOOP);
    (void)unlink(link_path);
    CHECK(lt_file_remove_under(root, "dir/file.txt") == 0);
    CHECK(snprintf(outside_file, sizeof(outside_file), "%s/leak.txt", outside) < (int)sizeof(outside_file));
    (void)unlink(outside_file);
    (void)rmdir(outside);
    CHECK(snprintf(joined, sizeof(joined), "%s/dir", root) < (int)sizeof(joined));
    (void)rmdir(joined);
    (void)rmdir(root);
    return 0;
}
