#ifndef MR_CORE_H
#define MR_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>

#define MR_MAX_TRACKS 2048
#define MR_MAX_SOURCES 32
#define MR_MAX_ROOMS 64
#define MR_MAX_QUEUE 128
#define MR_MAX_MEMBERS 64
#define MR_TOKEN_LEN 33

typedef enum mr_track_kind {
    MR_TRACK_LOCAL = 1,
    MR_TRACK_URL = 2,
    MR_TRACK_SUBSONIC = 3,
    MR_TRACK_JELLYFIN = 4
} mr_track_kind_t;

typedef struct mr_track {
    char id[32];
    char source_id[32];
    mr_track_kind_t kind;
    char title[256];
    char artist[128];
    char uri[1024];
    char mime[96];
    int duration_sec;
    bool playable;
} mr_track_t;

typedef struct mr_source {
    char id[32];
    char type[32];
    char name[128];
    char root[1024];
    bool enabled;
} mr_source_t;

typedef struct mr_library {
    mr_source_t sources[MR_MAX_SOURCES];
    size_t source_count;
    mr_track_t tracks[MR_MAX_TRACKS];
    size_t track_count;
} mr_library_t;

typedef enum mr_play_state {
    MR_PLAY_STOPPED = 0,
    MR_PLAY_PLAYING = 1,
    MR_PLAY_PAUSED = 2
} mr_play_state_t;

typedef struct mr_queue_item {
    char track_id[32];
    char requested_by[64];
    int votes;
} mr_queue_item_t;

typedef struct mr_member {
    char session_id[MR_TOKEN_LEN];
    char name[64];
    bool owner;
    bool online;
} mr_member_t;

typedef struct mr_room {
    char id[16];
    char name[128];
    char join_token[MR_TOKEN_LEN];
    char owner_token[MR_TOKEN_LEN];
    mr_member_t members[MR_MAX_MEMBERS];
    size_t member_count;
    mr_queue_item_t queue[MR_MAX_QUEUE];
    size_t queue_count;
    char current_track_id[32];
    mr_play_state_t state;
    int64_t position_ms;
    int64_t started_at_ms;
    uint64_t version;
} mr_room_t;

typedef struct mr_room_manager {
    mr_room_t rooms[MR_MAX_ROOMS];
    size_t room_count;
} mr_room_manager_t;

void mr_library_init(mr_library_t *library);
void mr_room_manager_init(mr_room_manager_t *rooms);

int mr_library_add_source(mr_library_t *library, const char *type, const char *name, const char *root, char out_id[32]);
int mr_library_scan_local(mr_library_t *library, const char *source_id);
int mr_library_load_m3u(mr_library_t *library, const char *source_id, const char *path);
int mr_library_add_url_track(mr_library_t *library, const char *source_id, const char *title, const char *url);
const mr_track_t *mr_library_find_track(const mr_library_t *library, const char *track_id);
int mr_library_search_json(const mr_library_t *library, const char *query, const char *source_id, size_t limit, lt_buf_t *out);
int mr_sources_json(const mr_library_t *library, lt_buf_t *out);

int mr_room_create(mr_room_manager_t *rooms, const char *name, mr_room_t **out_room);
mr_room_t *mr_room_find(mr_room_manager_t *rooms, const char *room_id);
int mr_room_join(mr_room_t *room, const char *token, const char *name, char out_session[MR_TOKEN_LEN], bool *out_owner);
bool mr_room_token_is_owner(const mr_room_t *room, const char *token);
bool mr_room_token_can_join(const mr_room_t *room, const char *token);
int mr_room_enqueue(mr_room_t *room, const mr_library_t *library, const char *track_id, const char *requested_by);
int mr_room_play(mr_room_t *room, const char *owner_token, int64_t now_ms);
int mr_room_pause(mr_room_t *room, const char *owner_token, int64_t now_ms);
int mr_room_seek(mr_room_t *room, const char *owner_token, int64_t position_ms, int64_t now_ms);
int mr_room_vote_skip(mr_room_t *room, const char *session_id);
int mr_room_snapshot_json(const mr_room_t *room, const mr_library_t *library, lt_buf_t *out);

bool mr_url_is_safe_public_http(const char *url);
int64_t mr_now_ms(void);
void mr_make_token(char out[MR_TOKEN_LEN]);

#endif
