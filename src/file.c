#include <tools/file.h>

#include <tools/path.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static int lt_file_root_real(const char *root, char *out, size_t out_size)
{
    char resolved[PATH_MAX];
    size_t len;

    if (root == NULL || root[0] == '\0' || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (realpath(root, resolved) == NULL) {
        return -errno;
    }
    len = strlen(resolved);
    if (len >= out_size) {
        return -ENAMETOOLONG;
    }
    memcpy(out, resolved, len + 1u);
    return 0;
}

static bool lt_file_is_under_root(const char *root_real, const char *path)
{
    size_t root_len;

    if (root_real == NULL || path == NULL) {
        return false;
    }
    root_len = strlen(root_real);
    return strncmp(root_real, path, root_len) == 0 &&
           (path[root_len] == '\0' || path[root_len] == '/');
}

static int lt_file_check_no_symlink_components(const char *root_real, const char *normalized)
{
    char current[PATH_MAX];
    size_t current_len;
    const char *cursor;

    if (root_real == NULL || normalized == NULL) {
        return -EINVAL;
    }
    if (snprintf(current, sizeof(current), "%s", root_real) >= (int)sizeof(current)) {
        return -ENAMETOOLONG;
    }
    current_len = strlen(current);
    if (normalized[0] == '\0') {
        return 0;
    }

    cursor = normalized;
    while (*cursor != '\0') {
        const char *start = cursor;
        size_t len;
        struct stat st;

        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        len = (size_t)(cursor - start);
        if (current_len + 1u + len >= sizeof(current)) {
            return -ENAMETOOLONG;
        }
        current[current_len++] = '/';
        memcpy(current + current_len, start, len);
        current_len += len;
        current[current_len] = '\0';

        if (lstat(current, &st) != 0) {
            if (errno == ENOENT) {
                return 0;
            }
            return -errno;
        }
        if (S_ISLNK(st.st_mode)) {
            return -ELOOP;
        }
        if (*cursor == '/') {
            cursor++;
        }
    }
    return 0;
}

int lt_file_join_root(const char *root, const char *relative, char *out, size_t out_size)
{
    char root_real[PATH_MAX];
    char normalized[LT_FILE_PATH_MAX];
    int len;
    int rc;

    if (out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    rc = lt_file_root_real(root, root_real, sizeof(root_real));
    if (rc != 0) {
        return rc;
    }
    if (relative == NULL || relative[0] == '\0' || strcmp(relative, ".") == 0) {
        normalized[0] = '\0';
        len = snprintf(out, out_size, "%s", root_real);
    } else {
        if (lt_path_normalize_relative(relative, normalized, sizeof(normalized)) != 0) {
            return -EINVAL;
        }
        len = snprintf(out, out_size, "%s/%s", root_real, normalized);
    }
    if (len < 0 || (size_t)len >= out_size) {
        return -ENAMETOOLONG;
    }
    if (!lt_file_is_under_root(root_real, out)) {
        return -EACCES;
    }
    return lt_file_check_no_symlink_components(root_real, normalized);
}

bool lt_file_is_regular_mode(mode_t mode)
{
    return S_ISREG(mode);
}

static int lt_file_fill_info(const char *relative, const char *full_path, const char *name, lt_file_info_t *out_info)
{
    struct stat st;

    if (lstat(full_path, &st) != 0) {
        return -errno;
    }
    memset(out_info, 0, sizeof(*out_info));
    if (snprintf(out_info->name, sizeof(out_info->name), "%s", name == NULL ? "" : name) >=
        (int)sizeof(out_info->name) ||
        snprintf(out_info->path, sizeof(out_info->path), "%s", relative == NULL ? "" : relative) >=
        (int)sizeof(out_info->path)) {
        return -ENAMETOOLONG;
    }
    out_info->size = S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0u;
#if defined(__linux__)
    out_info->mtime_ms = (int64_t)st.st_mtim.tv_sec * 1000 + (int64_t)(st.st_mtim.tv_nsec / 1000000);
#else
    out_info->mtime_ms = (int64_t)st.st_mtime * 1000;
#endif
    out_info->mode = st.st_mode;
    out_info->is_dir = S_ISDIR(st.st_mode);
    out_info->is_regular = S_ISREG(st.st_mode);
    out_info->is_symlink = S_ISLNK(st.st_mode);
    return 0;
}

int lt_file_stat_under(const char *root, const char *relative, lt_file_info_t *out_info)
{
    char full[PATH_MAX];
    char normalized[LT_FILE_PATH_MAX];
    const char *name;
    int rc;

    if (out_info == NULL) {
        return -EINVAL;
    }
    rc = lt_file_join_root(root, relative, full, sizeof(full));
    if (rc != 0) {
        return rc;
    }
    if (relative == NULL || relative[0] == '\0' || strcmp(relative, ".") == 0) {
        normalized[0] = '\0';
        name = "";
    } else {
        rc = lt_path_normalize_relative(relative, normalized, sizeof(normalized));
        if (rc != 0) {
            return rc;
        }
        name = strrchr(normalized, '/');
        name = name == NULL ? normalized : name + 1u;
    }
    return lt_file_fill_info(normalized, full, name, out_info);
}

int lt_file_open_under(const char *root, const char *relative, int flags, mode_t mode, int *out_fd)
{
    char full[PATH_MAX];
    struct stat st;
    int fd;
    int rc;

    if (out_fd == NULL) {
        return -EINVAL;
    }
    *out_fd = -1;
    rc = lt_file_join_root(root, relative, full, sizeof(full));
    if (rc != 0) {
        return rc;
    }
    fd = open(full, flags | O_CLOEXEC | O_NOFOLLOW, mode);
    if (fd < 0) {
        return -errno;
    }
    if (fstat(fd, &st) != 0) {
        rc = -errno;
        close(fd);
        return rc;
    }
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) {
        close(fd);
        return -EINVAL;
    }
    *out_fd = fd;
    return 0;
}

int lt_file_list(const char *root, const char *relative, lt_file_info_t *entries,
                 size_t max_entries, size_t *out_count)
{
    char dir_path[PATH_MAX];
    DIR *dir;
    struct dirent *entry;
    size_t count = 0u;
    int rc;

    if ((entries == NULL && max_entries > 0u) || out_count == NULL) {
        return -EINVAL;
    }
    rc = lt_file_join_root(root, relative == NULL || relative[0] == '\0' ? "." : relative,
                           dir_path, sizeof(dir_path));
    if (rc != 0) {
        return rc;
    }
    dir = opendir(dir_path);
    if (dir == NULL) {
        return -errno;
    }
    while ((entry = readdir(dir)) != NULL) {
        char rel[LT_FILE_PATH_MAX];
        char full[PATH_MAX];

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        if (relative == NULL || relative[0] == '\0' || strcmp(relative, ".") == 0) {
            if (snprintf(rel, sizeof(rel), "%s", entry->d_name) >= (int)sizeof(rel)) {
                continue;
            }
        } else {
            char normalized[LT_FILE_PATH_MAX];
            if (lt_path_normalize_relative(relative, normalized, sizeof(normalized)) != 0 ||
                snprintf(rel, sizeof(rel), "%s/%s", normalized, entry->d_name) >= (int)sizeof(rel)) {
                continue;
            }
        }
        if (lt_file_join_root(root, rel, full, sizeof(full)) != 0) {
            continue;
        }
        if (count < max_entries) {
            (void)lt_file_fill_info(rel, full, entry->d_name, &entries[count]);
        }
        count++;
    }
    closedir(dir);
    *out_count = count;
    return count > max_entries ? -ENOSPC : 0;
}

int lt_file_mkdir_p(const char *path, mode_t mode)
{
    char tmp[PATH_MAX];
    size_t len;
    size_t i;

    if (path == NULL || path[0] == '\0') {
        return -EINVAL;
    }
    if (snprintf(tmp, sizeof(tmp), "%s", path) >= (int)sizeof(tmp)) {
        return -ENAMETOOLONG;
    }
    len = strlen(tmp);
    while (len > 1u && tmp[len - 1u] == '/') {
        tmp[--len] = '\0';
    }
    for (i = 1u; i <= len; i++) {
        if (tmp[i] == '/' || tmp[i] == '\0') {
            char saved = tmp[i];
            tmp[i] = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return -errno;
            }
            tmp[i] = saved;
        }
    }
    return 0;
}

int lt_file_mkdir_parent(const char *path, mode_t mode)
{
    char parent[PATH_MAX];
    char *slash;

    if (path == NULL || path[0] == '\0') {
        return -EINVAL;
    }
    if (snprintf(parent, sizeof(parent), "%s", path) >= (int)sizeof(parent)) {
        return -ENAMETOOLONG;
    }
    slash = strrchr(parent, '/');
    if (slash == NULL) {
        return 0;
    }
    if (slash == parent) {
        slash[1] = '\0';
    } else {
        *slash = '\0';
    }
    return lt_file_mkdir_p(parent, mode);
}

int lt_file_ensure_dir_under(const char *root, const char *relative, mode_t mode)
{
    char full[PATH_MAX];
    int rc = lt_file_join_root(root, relative, full, sizeof(full));

    if (rc != 0) {
        return rc;
    }
    return lt_file_mkdir_p(full, mode);
}

int lt_file_atomic_write(const char *root, const char *relative, const void *data, size_t len, mode_t mode)
{
    char final_path[PATH_MAX];
    char tmp_path[PATH_MAX];
    int fd;
    int rc;
    size_t written = 0u;
    const unsigned char *bytes = (const unsigned char *)data;

    if ((bytes == NULL && len > 0u) || relative == NULL) {
        return -EINVAL;
    }
    rc = lt_file_join_root(root, relative, final_path, sizeof(final_path));
    if (rc != 0) {
        return rc;
    }
    rc = lt_file_mkdir_parent(final_path, 0755);
    if (rc != 0) {
        return rc;
    }
    if (snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", final_path, (long)getpid()) >= (int)sizeof(tmp_path)) {
        return -ENAMETOOLONG;
    }
    fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, mode);
    if (fd < 0) {
        return -errno;
    }
    while (written < len) {
        ssize_t n = write(fd, bytes + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            rc = -errno;
            close(fd);
            (void)unlink(tmp_path);
            return rc;
        }
        written += (size_t)n;
    }
    if (fsync(fd) != 0) {
        rc = -errno;
        close(fd);
        (void)unlink(tmp_path);
        return rc;
    }
    if (close(fd) != 0) {
        rc = -errno;
        (void)unlink(tmp_path);
        return rc;
    }
    if (rename(tmp_path, final_path) != 0) {
        rc = -errno;
        (void)unlink(tmp_path);
        return rc;
    }
    return 0;
}

int lt_file_remove_under(const char *root, const char *relative)
{
    char full[PATH_MAX];
    int rc = lt_file_join_root(root, relative, full, sizeof(full));

    if (rc != 0) {
        return rc;
    }
    if (unlink(full) != 0) {
        return -errno;
    }
    return 0;
}
