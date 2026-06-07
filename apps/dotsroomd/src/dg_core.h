#ifndef DG_CORE_H
#define DG_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>

#define DG_VERSION "0.1.0"
#define DG_MIN_BOXES 2
#define DG_MAX_BOXES 8
#define DG_MAX_ROOMS 64
#define DG_MAX_SPECTATORS 16
#define DG_ROOM_ID_LEN 17
#define DG_TOKEN_LEN 33
#define DG_MAX_NAME 64

typedef enum dg_role {
    DG_ROLE_NONE = 0,
    DG_ROLE_P1 = 1,
    DG_ROLE_P2 = 2,
    DG_ROLE_SPECTATOR = 3
} dg_role_t;

typedef enum dg_room_state {
    DG_ROOM_WAITING = 0,
    DG_ROOM_PLAYING = 1,
    DG_ROOM_FINISHED = 2
} dg_room_state_t;

typedef enum dg_edge_dir {
    DG_EDGE_H = 1,
    DG_EDGE_V = 2
} dg_edge_dir_t;

typedef struct dg_participant {
    char token[DG_TOKEN_LEN];
    char name[DG_MAX_NAME];
    bool present;
} dg_participant_t;

typedef struct dg_move_result {
    bool completed;
    int boxes_claimed;
    dg_role_t next_turn;
    dg_role_t winner;
} dg_move_result_t;

typedef struct dg_room {
    char id[DG_ROOM_ID_LEN];
    char name[DG_MAX_NAME];
    char join_token[DG_TOKEN_LEN];
    int boxes_w;
    int boxes_h;
    dg_room_state_t state;
    dg_role_t turn;
    dg_role_t winner;
    dg_participant_t players[2];
    dg_participant_t spectators[DG_MAX_SPECTATORS];
    size_t spectator_count;
    bool h_edges[DG_MAX_BOXES + 1][DG_MAX_BOXES];
    bool v_edges[DG_MAX_BOXES][DG_MAX_BOXES + 1];
    unsigned char boxes[DG_MAX_BOXES][DG_MAX_BOXES];
    int score[2];
    int claimed_boxes;
    uint64_t version;
    int64_t created_ms;
    int64_t updated_ms;
    int64_t last_empty_ms;
} dg_room_t;

typedef struct dg_manager {
    dg_room_t rooms[DG_MAX_ROOMS];
    size_t room_count;
} dg_manager_t;

void dg_manager_init(dg_manager_t *manager);
int dg_room_create(dg_manager_t *manager, const char *name, int boxes_w, int boxes_h, dg_room_t **out_room);
dg_room_t *dg_room_find(dg_manager_t *manager, const char *room_id);
bool dg_room_token_valid(const dg_room_t *room, const char *token);
dg_role_t dg_room_role_for_token(const dg_room_t *room, const char *token);
int dg_room_join(dg_room_t *room, const char *join_token, const char *name,
                 char out_session_token[DG_TOKEN_LEN], dg_role_t *out_role);
int dg_room_claim_edge(dg_room_t *room, const char *session_token, dg_edge_dir_t dir,
                       int row, int col, uint64_t version, dg_move_result_t *out_result);
int dg_room_snapshot_json(const dg_room_t *room, const char *viewer_token, lt_buf_t *out);
int dg_manager_rooms_json(const dg_manager_t *manager, lt_buf_t *out);
const char *dg_role_name(dg_role_t role);
const char *dg_room_state_name(dg_room_state_t state);
const char *dg_edge_dir_name(dg_edge_dir_t dir);
int dg_parse_edge_dir(const char *text, dg_edge_dir_t *out_dir);

#endif
