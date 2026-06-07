#include "fx_core.h"

#include <tools/buf.h>
#include <tools/file.h>
#include <tools/hash.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char root[] = "/tmp/filexfer-core-XXXXXX";
    fx_manager_t manager;
    fx_upload_t *upload = NULL;
    fx_upload_t *reused = NULL;
    lt_file_info_t info;
    char sha[LT_SHA256_HEX_LEN];
    char full[FX_MAX_PATH + 256];
    lt_buf_t *json = NULL;

    CHECK(mkdtemp(root) != NULL);
    fx_manager_init(&manager, root, "tok");
    CHECK(fx_manager_prepare(&manager) == 0);
    CHECK(fx_token_ok(&manager, "tok"));
    CHECK(!fx_token_ok(&manager, "bad"));
    CHECK(lt_sha256_hex("payload", 7u, sha) == 0);
    CHECK(fx_upload_create(&manager, "inbox/payload.bin", 7u, sha, &upload) == 0);
    CHECK(upload != NULL);
    CHECK(upload->offset == 0u);
    CHECK(fx_upload_find_active(&manager, "inbox/payload.bin", 7u, sha) == upload);
    CHECK(fx_upload_append(&manager, upload, 1u, "x", 1u) == -34);
    CHECK(fx_upload_append(&manager, upload, 0u, "pay", 3u) == 0);
    reused = fx_upload_find_active(&manager, "/inbox/payload.bin", 7u, sha);
    CHECK(reused == upload);
    CHECK(reused->offset == 3u);
    CHECK(fx_upload_append(&manager, upload, 3u, "load", 4u) == 0);
    CHECK(fx_upload_commit(&manager, upload) == 0);
    CHECK(upload->state == FX_TRANSFER_DONE);
    CHECK(lt_file_stat_under(root, ".filexfer/state.jsonl", &info) == 0);
    CHECK(info.is_regular);
    CHECK(info.size > 0u);
    CHECK(fx_upload_find_active(&manager, "inbox/payload.bin", 7u, sha) == NULL);
    CHECK(lt_file_join_root(root, "inbox/payload.bin", full, sizeof(full)) == 0);
    CHECK(lt_sha256_file(full, sha) == 0);
    CHECK(strcmp(sha, "239f59ed55e737c77147cf55ad0c1b030b6d7ee748a7426952f9b852d5a935e5") == 0);
    CHECK(lt_buf_new(2048u, &json) == 0);
    CHECK(fx_files_json(&manager, "inbox", json) == 0);
    CHECK(strstr(lt_buf_data(json), "payload.bin") != NULL);
    lt_buf_clear(json);
    CHECK(fx_manifest_json(&manager, "inbox/payload.bin", json) == 0);
    CHECK(strstr(lt_buf_data(json), "sha256") != NULL);
    lt_buf_clear(json);
    CHECK(fx_transfers_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "transfers") != NULL);
    lt_buf_free(json);
    return 0;
}
