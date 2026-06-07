#ifndef FX_CORE_H
#define FX_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/hash.h>

#define FX_VERSION "0.1.0"
#define FX_TOKEN_LEN 33
#define FX_ID_LEN 24
#define FX_MAX_UPLOADS 64
#define FX_MAX_TRANSFERS 256
#define FX_MAX_PATH 768
#define FX_CHUNK_SIZE (256u * 1024u)
#define FX_MAX_UPLOAD_SIZE (4ULL * 1024ULL * 1024ULL * 1024ULL)

typedef enum fx_transfer_kind {
    FX_TRANSFER_UPLOAD = 1,
    FX_TRANSFER_DOWNLOAD = 2,
    FX_TRANSFER_TCP_PUT = 3,
    FX_TRANSFER_TCP_GET = 4
} fx_transfer_kind_t;

typedef enum fx_transfer_state {
    FX_TRANSFER_ACTIVE = 1,
    FX_TRANSFER_DONE = 2,
    FX_TRANSFER_CANCELED = 3,
    FX_TRANSFER_ERROR = 4
} fx_transfer_state_t;

struct fx_transfer;

typedef struct fx_upload {
    char id[FX_ID_LEN];
    char path[FX_MAX_PATH];
    char tmp_path[FX_MAX_PATH];
    char sha256[LT_SHA256_HEX_LEN];
    uint64_t size;
    uint64_t offset;
    int64_t created_ms;
    fx_transfer_state_t state;
    struct fx_transfer *transfer;
} fx_upload_t;

typedef struct fx_transfer {
    char id[FX_ID_LEN];
    fx_transfer_kind_t kind;
    fx_transfer_state_t state;
    char path[FX_MAX_PATH];
    uint64_t size;
    uint64_t offset;
    int64_t updated_ms;
    char error[128];
} fx_transfer_t;

typedef struct fx_manager {
    char root[FX_MAX_PATH];
    char token[FX_TOKEN_LEN];
    fx_upload_t uploads[FX_MAX_UPLOADS];
    size_t upload_count;
    fx_transfer_t transfers[FX_MAX_TRANSFERS];
    size_t transfer_start;
    size_t transfer_count;
    unsigned long next_id;
} fx_manager_t;

void fx_manager_init(fx_manager_t *manager, const char *root, const char *token);
int fx_manager_prepare(fx_manager_t *manager);
void fx_make_token(char out[FX_TOKEN_LEN]);
bool fx_token_ok(const fx_manager_t *manager, const char *token);
int fx_upload_create(fx_manager_t *manager, const char *path, uint64_t size,
                     const char *sha256, fx_upload_t **out_upload);
fx_upload_t *fx_upload_find(fx_manager_t *manager, const char *id);
fx_upload_t *fx_upload_find_active(fx_manager_t *manager, const char *path,
                                   uint64_t size, const char *sha256);
int fx_upload_append(fx_manager_t *manager, fx_upload_t *upload, uint64_t offset,
                     const void *data, size_t len);
int fx_upload_commit(fx_manager_t *manager, fx_upload_t *upload);
int fx_upload_cancel(fx_manager_t *manager, fx_upload_t *upload);
fx_transfer_t *fx_transfer_add(fx_manager_t *manager, fx_transfer_kind_t kind,
                               const char *path, uint64_t size);
void fx_transfer_update(fx_transfer_t *transfer, fx_transfer_state_t state,
                        uint64_t offset, const char *error);
int fx_files_json(fx_manager_t *manager, const char *relative, lt_buf_t *out);
int fx_upload_json(const fx_upload_t *upload, lt_buf_t *out);
int fx_transfers_json(const fx_manager_t *manager, lt_buf_t *out);
int fx_manifest_json(fx_manager_t *manager, const char *relative, lt_buf_t *out);
const char *fx_transfer_state_name(fx_transfer_state_t state);
const char *fx_transfer_kind_name(fx_transfer_kind_t kind);

#endif
