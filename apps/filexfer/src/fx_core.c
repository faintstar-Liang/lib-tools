#include "fx_core.h"

#include <tools/file.h>
#include <tools/hash.h>
#include <tools/json.h>
#include <tools/path.h>
#include <tools/time.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void fx_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

void fx_make_token(char out[FX_TOKEN_LEN])
{
    unsigned char bytes[16];
    ssize_t n = -1;
    int fd;
    size_t i;
    static unsigned long counter = 1u;
    static const char hex[] = "0123456789abcdef";

    if (out == NULL) {
        return;
    }
    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        n = read(fd, bytes, sizeof(bytes));
        close(fd);
    }
    if (n != (ssize_t)sizeof(bytes)) {
        uint64_t seed = (uint64_t)lt_time_wall_ms() ^ ((uint64_t)getpid() << 17u) ^ counter++;
        for (i = 0u; i < sizeof(bytes); i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            bytes[i] = (unsigned char)(seed >> 32u);
        }
    }
    for (i = 0u; i < sizeof(bytes); i++) {
        out[i * 2u] = hex[(bytes[i] >> 4u) & 0x0fu];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
    out[FX_TOKEN_LEN - 1u] = '\0';
}

void fx_manager_init(fx_manager_t *manager, const char *root, const char *token)
{
    if (manager == NULL) {
        return;
    }
    memset(manager, 0, sizeof(*manager));
    fx_copy(manager->root, sizeof(manager->root), root != NULL && root[0] != '\0' ? root : ".");
    if (token != NULL && token[0] != '\0' && strcmp(token, "auto") != 0) {
        fx_copy(manager->token, sizeof(manager->token), token);
    } else {
        fx_make_token(manager->token);
    }
    manager->next_id = 1u;
}

int fx_manager_prepare(fx_manager_t *manager)
{
    int rc;

    if (manager == NULL) {
        return -EINVAL;
    }
    rc = lt_file_mkdir_p(manager->root, 0755);
    if (rc != 0) {
        return rc;
    }
    rc = lt_file_ensure_dir_under(manager->root, ".filexfer/tmp", 0700);
    if (rc != 0) {
        return rc;
    }
    return lt_file_ensure_dir_under(manager->root, ".filexfer", 0700);
}

bool fx_token_ok(const fx_manager_t *manager, const char *token)
{
    return manager != NULL && token != NULL && manager->token[0] != '\0' &&
           strcmp(manager->token, token) == 0;
}

static int fx_normalize_user_path(const char *path, char *out, size_t out_size)
{
    const char *p = path;

    if (p == NULL || p[0] == '\0') {
        return -EINVAL;
    }
    while (*p == '/') {
        p++;
    }
    if (*p == '\0') {
        return -EINVAL;
    }
    if (strncmp(p, "files/", 6u) == 0) {
        p += 6u;
    }
    if (strncmp(p, "download/", 9u) == 0) {
        p += 9u;
    }
    return lt_path_normalize_relative(p, out, out_size);
}

static void fx_make_id(fx_manager_t *manager, const char *prefix, char out[FX_ID_LEN])
{
    unsigned long id = manager->next_id++;
    (void)snprintf(out, FX_ID_LEN, "%s%08lu", prefix, id);
}

static int fx_write_all_fd(int fd, const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t written = 0u;

    if (fd < 0 || (bytes == NULL && len > 0u)) {
        return -EINVAL;
    }
    while (written < len) {
        ssize_t n = write(fd, bytes + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EPIPE;
        }
        written += (size_t)n;
    }
    return 0;
}

static int fx_state_append_upload(fx_manager_t *manager, const char *event,
                                  const fx_upload_t *upload)
{
    char full[FX_MAX_PATH + 256];
    lt_buf_t *line = NULL;
    int fd;
    int rc;

    if (manager == NULL || event == NULL || upload == NULL) {
        return -EINVAL;
    }
    rc = lt_file_join_root(manager->root, ".filexfer/state.jsonl", full, sizeof(full));
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(512u, &line);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(line, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(line, "type", "upload", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(line, "event", event, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(line, "time_ms", lt_time_wall_ms(), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(line, "upload_id", upload->id, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(line, "path", upload->path, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(line, "size", (int64_t)upload->size, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(line, "offset", (int64_t)upload->offset, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(line, "state", fx_transfer_state_name(upload->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(line, "sha256", upload->sha256, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(line, "}\n");
    if (rc != 0) {
        lt_buf_free(line);
        return rc;
    }
    fd = open(full, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        lt_buf_free(line);
        return -errno;
    }
    rc = fx_write_all_fd(fd, lt_buf_data(line), lt_buf_size(line));
    if (rc == 0 && fsync(fd) != 0) {
        rc = -errno;
    }
    if (close(fd) != 0 && rc == 0) {
        rc = -errno;
    }
    lt_buf_free(line);
    return rc;
}

fx_transfer_t *fx_transfer_add(fx_manager_t *manager, fx_transfer_kind_t kind,
                               const char *path, uint64_t size)
{
    fx_transfer_t *transfer;
    size_t index;

    if (manager == NULL) {
        return NULL;
    }
    if (manager->transfer_count < FX_MAX_TRANSFERS) {
        index = (manager->transfer_start + manager->transfer_count) % FX_MAX_TRANSFERS;
        manager->transfer_count++;
    } else {
        index = manager->transfer_start;
        manager->transfer_start = (manager->transfer_start + 1u) % FX_MAX_TRANSFERS;
    }
    transfer = &manager->transfers[index];
    memset(transfer, 0, sizeof(*transfer));
    fx_make_id(manager, "t", transfer->id);
    transfer->kind = kind;
    transfer->state = FX_TRANSFER_ACTIVE;
    fx_copy(transfer->path, sizeof(transfer->path), path);
    transfer->size = size;
    transfer->updated_ms = lt_time_wall_ms();
    return transfer;
}

void fx_transfer_update(fx_transfer_t *transfer, fx_transfer_state_t state,
                        uint64_t offset, const char *error)
{
    if (transfer == NULL) {
        return;
    }
    transfer->state = state;
    transfer->offset = offset;
    transfer->updated_ms = lt_time_wall_ms();
    fx_copy(transfer->error, sizeof(transfer->error), error);
}

int fx_upload_create(fx_manager_t *manager, const char *path, uint64_t size,
                     const char *sha256, fx_upload_t **out_upload)
{
    fx_upload_t *upload;
    char rel[FX_MAX_PATH];

    if (manager == NULL || path == NULL || sha256 == NULL || out_upload == NULL) {
        return -EINVAL;
    }
    if (size > FX_MAX_UPLOAD_SIZE || strlen(sha256) != LT_SHA256_HEX_LEN - 1u) {
        return -EINVAL;
    }
    if (fx_normalize_user_path(path, rel, sizeof(rel)) != 0) {
        return -EINVAL;
    }
    if (manager->upload_count >= FX_MAX_UPLOADS) {
        return -ENOSPC;
    }
    upload = &manager->uploads[manager->upload_count++];
    memset(upload, 0, sizeof(*upload));
    fx_make_id(manager, "u", upload->id);
    fx_copy(upload->path, sizeof(upload->path), rel);
    fx_copy(upload->sha256, sizeof(upload->sha256), sha256);
    {
        char upload_id[FX_ID_LEN];
        fx_copy(upload_id, sizeof(upload_id), upload->id);
        (void)snprintf(upload->tmp_path, sizeof(upload->tmp_path), ".filexfer/tmp/%s.part", upload_id);
    }
    upload->size = size;
    upload->created_ms = lt_time_wall_ms();
    upload->state = FX_TRANSFER_ACTIVE;
    if (lt_file_atomic_write(manager->root, upload->tmp_path, "", 0u, 0600) != 0) {
        manager->upload_count--;
        memset(upload, 0, sizeof(*upload));
        return -EIO;
    }
    *out_upload = upload;
    upload->transfer = fx_transfer_add(manager, FX_TRANSFER_UPLOAD, upload->path, upload->size);
    (void)fx_state_append_upload(manager, "create", upload);
    return 0;
}

fx_upload_t *fx_upload_find(fx_manager_t *manager, const char *id)
{
    size_t i;

    if (manager == NULL || id == NULL) {
        return NULL;
    }
    for (i = 0u; i < manager->upload_count; i++) {
        if (strcmp(manager->uploads[i].id, id) == 0) {
            return &manager->uploads[i];
        }
    }
    return NULL;
}

fx_upload_t *fx_upload_find_active(fx_manager_t *manager, const char *path,
                                   uint64_t size, const char *sha256)
{
    char rel[FX_MAX_PATH];
    size_t i;

    if (manager == NULL || path == NULL || sha256 == NULL ||
        strlen(sha256) != LT_SHA256_HEX_LEN - 1u ||
        fx_normalize_user_path(path, rel, sizeof(rel)) != 0) {
        return NULL;
    }
    for (i = 0u; i < manager->upload_count; i++) {
        fx_upload_t *upload = &manager->uploads[i];
        if (upload->state == FX_TRANSFER_ACTIVE &&
            upload->size == size &&
            strcmp(upload->path, rel) == 0 &&
            strcmp(upload->sha256, sha256) == 0) {
            return upload;
        }
    }
    return NULL;
}

int fx_upload_append(fx_manager_t *manager, fx_upload_t *upload, uint64_t offset,
                     const void *data, size_t len)
{
    char full[FX_MAX_PATH + 256];
    int fd;
    int rc;
    size_t written = 0u;
    const unsigned char *bytes = (const unsigned char *)data;

    if (manager == NULL || upload == NULL || (bytes == NULL && len > 0u) ||
        upload->state != FX_TRANSFER_ACTIVE) {
        return -EINVAL;
    }
    if (offset != upload->offset || offset + len > upload->size) {
        return -ERANGE;
    }
    rc = lt_file_join_root(manager->root, upload->tmp_path, full, sizeof(full));
    if (rc != 0) {
        return rc;
    }
    fd = open(full, O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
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
            return rc;
        }
        written += (size_t)n;
    }
    if (fsync(fd) != 0) {
        rc = -errno;
        close(fd);
        return rc;
    }
    close(fd);
    upload->offset += len;
    fx_transfer_update(upload->transfer, FX_TRANSFER_ACTIVE, upload->offset, NULL);
    (void)fx_state_append_upload(manager, "progress", upload);
    return 0;
}

int fx_upload_commit(fx_manager_t *manager, fx_upload_t *upload)
{
    char tmp_full[FX_MAX_PATH + 256];
    char final_full[FX_MAX_PATH + 256];
    char got[LT_SHA256_HEX_LEN];
    int rc;

    if (manager == NULL || upload == NULL || upload->state != FX_TRANSFER_ACTIVE) {
        return -EINVAL;
    }
    if (upload->offset != upload->size) {
        return -ERANGE;
    }
    rc = lt_file_join_root(manager->root, upload->tmp_path, tmp_full, sizeof(tmp_full));
    if (rc != 0) {
        return rc;
    }
    rc = lt_sha256_file(tmp_full, got);
    if (rc != 0) {
        return rc;
    }
    if (strcmp(got, upload->sha256) != 0) {
        upload->state = FX_TRANSFER_ERROR;
        fx_transfer_update(upload->transfer, FX_TRANSFER_ERROR, upload->offset, "sha256 mismatch");
        return -EBADMSG;
    }
    rc = lt_file_join_root(manager->root, upload->path, final_full, sizeof(final_full));
    if (rc != 0) {
        return rc;
    }
    rc = lt_file_mkdir_parent(final_full, 0755);
    if (rc != 0) {
        return rc;
    }
    if (rename(tmp_full, final_full) != 0) {
        return -errno;
    }
    upload->state = FX_TRANSFER_DONE;
    fx_transfer_update(upload->transfer, FX_TRANSFER_DONE, upload->offset, NULL);
    (void)fx_state_append_upload(manager, "commit", upload);
    return 0;
}

int fx_upload_cancel(fx_manager_t *manager, fx_upload_t *upload)
{
    if (manager == NULL || upload == NULL) {
        return -EINVAL;
    }
    (void)lt_file_remove_under(manager->root, upload->tmp_path);
    upload->state = FX_TRANSFER_CANCELED;
    fx_transfer_update(upload->transfer, FX_TRANSFER_CANCELED, upload->offset, NULL);
    (void)fx_state_append_upload(manager, "cancel", upload);
    return 0;
}

const char *fx_transfer_state_name(fx_transfer_state_t state)
{
    switch (state) {
    case FX_TRANSFER_ACTIVE:
        return "active";
    case FX_TRANSFER_DONE:
        return "done";
    case FX_TRANSFER_CANCELED:
        return "canceled";
    case FX_TRANSFER_ERROR:
        return "error";
    default:
        return "unknown";
    }
}

const char *fx_transfer_kind_name(fx_transfer_kind_t kind)
{
    switch (kind) {
    case FX_TRANSFER_UPLOAD:
        return "upload";
    case FX_TRANSFER_DOWNLOAD:
        return "download";
    case FX_TRANSFER_TCP_PUT:
        return "tcp_put";
    case FX_TRANSFER_TCP_GET:
        return "tcp_get";
    default:
        return "unknown";
    }
}

static int fx_file_info_json(const lt_file_info_t *info, lt_buf_t *out)
{
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", info->name, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "path", info->path, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "size", (int64_t)info->size, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "mtime_ms", info->mtime_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "dir", info->is_dir, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "regular", info->is_regular, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "symlink", info->is_symlink, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int fx_files_json(fx_manager_t *manager, const char *relative, lt_buf_t *out)
{
    lt_file_info_t entries[256];
    size_t count = 0u;
    size_t limit;
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_file_list(manager->root, relative == NULL || relative[0] == '\0' ? "." : relative,
                      entries, sizeof(entries) / sizeof(entries[0]), &count);
    if (rc != 0 && rc != -ENOSPC) {
        return rc;
    }
    limit = count > sizeof(entries) / sizeof(entries[0]) ? sizeof(entries) / sizeof(entries[0]) : count;
    rc = lt_buf_append_cstr(out, "{\"files\":[");
    for (i = 0u; rc == 0 && i < limit; i++) {
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : fx_file_info_json(&entries[i], out);
    }
    rc = rc != 0 ? rc : lt_buf_appendf(out, "],\"truncated\":%s}", count > limit ? "true" : "false");
    return rc;
}

int fx_upload_json(const fx_upload_t *upload, lt_buf_t *out)
{
    int rc;

    if (upload == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "upload_id", upload->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "path", upload->path, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "size", (int64_t)upload->size, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "offset", (int64_t)upload->offset, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "chunk_size", (int64_t)FX_CHUNK_SIZE, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "sha256", upload->sha256, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", fx_transfer_state_name(upload->state), true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int fx_transfers_json(const fx_manager_t *manager, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"transfers\":[");
    for (i = 0u; rc == 0 && i < manager->transfer_count; i++) {
        size_t index = (manager->transfer_start + i) % FX_MAX_TRANSFERS;
        const fx_transfer_t *transfer = &manager->transfers[index];
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", transfer->id, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "kind", fx_transfer_kind_name(transfer->kind), true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", fx_transfer_state_name(transfer->state), true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "path", transfer->path, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "size", (int64_t)transfer->size, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "offset", (int64_t)transfer->offset, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "error", transfer->error, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int fx_manifest_json(fx_manager_t *manager, const char *relative, lt_buf_t *out)
{
    lt_file_info_t info;
    char full[FX_MAX_PATH + 256];
    char sha[LT_SHA256_HEX_LEN] = "";
    int rc;

    if (manager == NULL || relative == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_file_stat_under(manager->root, relative, &info);
    if (rc != 0 || !info.is_regular || info.is_symlink) {
        return rc != 0 ? rc : -EINVAL;
    }
    rc = lt_file_join_root(manager->root, relative, full, sizeof(full));
    if (rc != 0) {
        return rc;
    }
    rc = lt_sha256_file(full, sha);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "path", info.path, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "size", (int64_t)info.size, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "mtime_ms", info.mtime_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "chunk_size", (int64_t)FX_CHUNK_SIZE, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "sha256", sha, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}
