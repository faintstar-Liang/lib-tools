#ifndef LT_FILE_H
#define LT_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_FILE_PATH_MAX 1024
#define LT_FILE_NAME_MAX 256

typedef struct lt_file_info {
    char name[LT_FILE_NAME_MAX];
    char path[LT_FILE_PATH_MAX];
    uint64_t size;
    int64_t mtime_ms;
    mode_t mode;
    bool is_dir;
    bool is_regular;
    bool is_symlink;
} lt_file_info_t;

LT_API int lt_file_join_root(const char *root, const char *relative, char *out, size_t out_size);
LT_API int lt_file_stat_under(const char *root, const char *relative, lt_file_info_t *out_info);
LT_API int lt_file_open_under(const char *root, const char *relative, int flags, mode_t mode, int *out_fd);
LT_API int lt_file_list(const char *root, const char *relative, lt_file_info_t *entries,
                        size_t max_entries, size_t *out_count);
LT_API int lt_file_mkdir_p(const char *path, mode_t mode);
LT_API int lt_file_mkdir_parent(const char *path, mode_t mode);
LT_API int lt_file_ensure_dir_under(const char *root, const char *relative, mode_t mode);
LT_API int lt_file_atomic_write(const char *root, const char *relative, const void *data, size_t len, mode_t mode);
LT_API int lt_file_remove_under(const char *root, const char *relative);
LT_API bool lt_file_is_regular_mode(mode_t mode);

#ifdef __cplusplus
}
#endif

#endif
