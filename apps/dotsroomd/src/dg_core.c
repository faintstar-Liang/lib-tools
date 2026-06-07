#include "dg_core.h"

#include <tools/json.h>
#include <tools/random.h>
#include <tools/time.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void dg_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

void dg_manager_init(dg_manager_t *manager)
{
    if (manager != NULL) {
        memset(manager, 0, sizeof(*manager));
    }
}

const char *dg_role_name(dg_role_t role)
{
    switch (role) {
    case DG_ROLE_P1:
        return "p1";
    case DG_ROLE_P2:
        return "p2";
    case DG_ROLE_SPECTATOR:
        return "spectator";
    case DG_ROLE_NONE:
    default:
        return "none";
    }
}

const char *dg_room_state_name(dg_room_state_t state)
{
    switch (state) {
    case DG_ROOM_WAITING:
        return "waiting";
    case DG_ROOM_PLAYING:
        return "playing";
    case DG_ROOM_FINISHED:
        return "finished";
    default:
        return "unknown";
    }
}

const char *dg_edge_dir_name(dg_edge_dir_t dir)
{
    return dir == DG_EDGE_H ? "h" : dir == DG_EDGE_V ? "v" : "";
}

int dg_parse_edge_dir(const char *text, dg_edge_dir_t *out_dir)
{
    if (text == NULL || out_dir == NULL) {
        return -EINVAL;
    }
    if (strcmp(text, "h") == 0 || strcmp(text, "horizontal") == 0) {
        *out_dir = DG_EDGE_H;
        return 0;
    }
    if (strcmp(text, "v") == 0 || strcmp(text, "vertical") == 0) {
        *out_dir = DG_EDGE_V;
        return 0;
    }
    return -EINVAL;
}

static int dg_make_unique_id(dg_manager_t *manager, char out[DG_ROOM_ID_LEN])
{
    int tries;

    for (tries = 0; tries < 16; tries++) {
        if (lt_random_hex(out, DG_ROOM_ID_LEN, 8u) != 0) {
            return -EIO;
        }
        if (dg_room_find(manager, out) == NULL) {
            return 0;
        }
    }
    return -EEXIST;
}

static int dg_make_token(char out[DG_TOKEN_LEN])
{
    return lt_random_hex(out, DG_TOKEN_LEN, 16u);
}

int dg_room_create(dg_manager_t *manager, const char *name, int boxes_w, int boxes_h, dg_room_t **out_room)
{
    dg_room_t *room;
    int rc;

    if (manager == NULL || out_room == NULL) {
        return -EINVAL;
    }
    *out_room = NULL;
    if (boxes_w == 0) {
        boxes_w = 4;
    }
    if (boxes_h == 0) {
        boxes_h = 4;
    }
    if (boxes_w < DG_MIN_BOXES || boxes_w > DG_MAX_BOXES ||
        boxes_h < DG_MIN_BOXES || boxes_h > DG_MAX_BOXES) {
        return -EINVAL;
    }
    if (manager->room_count >= DG_MAX_ROOMS) {
        return -ENOSPC;
    }
    room = &manager->rooms[manager->room_count];
    memset(room, 0, sizeof(*room));
    rc = dg_make_unique_id(manager, room->id);
    rc = rc != 0 ? rc : dg_make_token(room->join_token);
    rc = rc != 0 ? rc : dg_make_token(room->players[0].token);
    if (rc != 0) {
        memset(room, 0, sizeof(*room));
        return rc;
    }
    dg_copy(room->name, sizeof(room->name), name != NULL && name[0] != '\0' ? name : "Dots Room");
    dg_copy(room->players[0].name, sizeof(room->players[0].name), "Player 1");
    room->players[0].present = true;
    room->boxes_w = boxes_w;
    room->boxes_h = boxes_h;
    room->state = DG_ROOM_WAITING;
    room->turn = DG_ROLE_P1;
    room->version = 1u;
    room->created_ms = lt_time_wall_ms();
    room->updated_ms = room->created_ms;
    room->last_empty_ms = 0;
    manager->room_count++;
    *out_room = room;
    return 0;
}

dg_room_t *dg_room_find(dg_manager_t *manager, const char *room_id)
{
    size_t i;

    if (manager == NULL || room_id == NULL) {
        return NULL;
    }
    for (i = 0u; i < manager->room_count; i++) {
        if (strcmp(manager->rooms[i].id, room_id) == 0) {
            return &manager->rooms[i];
        }
    }
    return NULL;
}

dg_role_t dg_room_role_for_token(const dg_room_t *room, const char *token)
{
    size_t i;

    if (room == NULL || token == NULL || token[0] == '\0') {
        return DG_ROLE_NONE;
    }
    if (strcmp(room->players[0].token, token) == 0) {
        return DG_ROLE_P1;
    }
    if (room->players[1].token[0] != '\0' && strcmp(room->players[1].token, token) == 0) {
        return DG_ROLE_P2;
    }
    for (i = 0u; i < room->spectator_count; i++) {
        if (strcmp(room->spectators[i].token, token) == 0) {
            return DG_ROLE_SPECTATOR;
        }
    }
    if (strcmp(room->join_token, token) == 0) {
        return DG_ROLE_SPECTATOR;
    }
    return DG_ROLE_NONE;
}

bool dg_room_token_valid(const dg_room_t *room, const char *token)
{
    return dg_room_role_for_token(room, token) != DG_ROLE_NONE;
}

int dg_room_join(dg_room_t *room, const char *join_token, const char *name,
                 char out_session_token[DG_TOKEN_LEN], dg_role_t *out_role)
{
    dg_participant_t *participant = NULL;
    dg_role_t role;
    int rc;

    if (room == NULL || join_token == NULL || out_session_token == NULL ||
        strcmp(room->join_token, join_token) != 0) {
        return -EACCES;
    }
    if (room->players[1].token[0] == '\0') {
        participant = &room->players[1];
        role = DG_ROLE_P2;
    } else {
        if (room->spectator_count >= DG_MAX_SPECTATORS) {
            return -ENOSPC;
        }
        participant = &room->spectators[room->spectator_count++];
        role = DG_ROLE_SPECTATOR;
    }
    memset(participant, 0, sizeof(*participant));
    rc = dg_make_token(participant->token);
    if (rc != 0) {
        if (role == DG_ROLE_SPECTATOR) {
            room->spectator_count--;
        }
        return rc;
    }
    dg_copy(participant->name, sizeof(participant->name),
            name != NULL && name[0] != '\0' ? name :
            (role == DG_ROLE_P2 ? "Player 2" : "Spectator"));
    participant->present = true;
    if (role == DG_ROLE_P2 && room->state == DG_ROOM_WAITING) {
        room->state = DG_ROOM_PLAYING;
    }
    room->version++;
    room->updated_ms = lt_time_wall_ms();
    dg_copy(out_session_token, DG_TOKEN_LEN, participant->token);
    if (out_role != NULL) {
        *out_role = role;
    }
    return 0;
}

static bool dg_edge_valid(const dg_room_t *room, dg_edge_dir_t dir, int row, int col)
{
    if (dir == DG_EDGE_H) {
        return row >= 0 && row <= room->boxes_h && col >= 0 && col < room->boxes_w;
    }
    if (dir == DG_EDGE_V) {
        return row >= 0 && row < room->boxes_h && col >= 0 && col <= room->boxes_w;
    }
    return false;
}

static bool dg_edge_taken(const dg_room_t *room, dg_edge_dir_t dir, int row, int col)
{
    return dir == DG_EDGE_H ? room->h_edges[row][col] : room->v_edges[row][col];
}

static void dg_edge_set(dg_room_t *room, dg_edge_dir_t dir, int row, int col)
{
    if (dir == DG_EDGE_H) {
        room->h_edges[row][col] = true;
    } else {
        room->v_edges[row][col] = true;
    }
}

static bool dg_box_complete(const dg_room_t *room, int row, int col)
{
    return room->h_edges[row][col] && room->h_edges[row + 1][col] &&
           room->v_edges[row][col] && room->v_edges[row][col + 1];
}

static int dg_claim_box_if_complete(dg_room_t *room, int row, int col, dg_role_t role)
{
    if (row < 0 || row >= room->boxes_h || col < 0 || col >= room->boxes_w) {
        return 0;
    }
    if (room->boxes[row][col] != 0u || !dg_box_complete(room, row, col)) {
        return 0;
    }
    room->boxes[row][col] = (unsigned char)role;
    room->score[role == DG_ROLE_P1 ? 0 : 1]++;
    room->claimed_boxes++;
    return 1;
}

int dg_room_claim_edge(dg_room_t *room, const char *session_token, dg_edge_dir_t dir,
                       int row, int col, uint64_t version, dg_move_result_t *out_result)
{
    dg_role_t role;
    int claimed = 0;

    if (room == NULL || session_token == NULL) {
        return -EINVAL;
    }
    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
    }
    role = dg_room_role_for_token(room, session_token);
    if (role != DG_ROLE_P1 && role != DG_ROLE_P2) {
        return -EACCES;
    }
    if (room->state != DG_ROOM_PLAYING) {
        return -EAGAIN;
    }
    if (role != room->turn) {
        return -EPERM;
    }
    if (version != 0u && version != room->version) {
        return -ESTALE;
    }
    if (!dg_edge_valid(room, dir, row, col)) {
        return -ERANGE;
    }
    if (dg_edge_taken(room, dir, row, col)) {
        return -EEXIST;
    }

    dg_edge_set(room, dir, row, col);
    if (dir == DG_EDGE_H) {
        claimed += dg_claim_box_if_complete(room, row - 1, col, role);
        claimed += dg_claim_box_if_complete(room, row, col, role);
    } else {
        claimed += dg_claim_box_if_complete(room, row, col - 1, role);
        claimed += dg_claim_box_if_complete(room, row, col, role);
    }
    if (claimed == 0) {
        room->turn = role == DG_ROLE_P1 ? DG_ROLE_P2 : DG_ROLE_P1;
    }
    if (room->claimed_boxes == room->boxes_w * room->boxes_h) {
        room->state = DG_ROOM_FINISHED;
        if (room->score[0] > room->score[1]) {
            room->winner = DG_ROLE_P1;
        } else if (room->score[1] > room->score[0]) {
            room->winner = DG_ROLE_P2;
        } else {
            room->winner = DG_ROLE_NONE;
        }
    }
    room->version++;
    room->updated_ms = lt_time_wall_ms();
    if (out_result != NULL) {
        out_result->completed = true;
        out_result->boxes_claimed = claimed;
        out_result->next_turn = room->turn;
        out_result->winner = room->winner;
    }
    return 0;
}

static int dg_append_participant_json(const dg_participant_t *participant, dg_role_t role, lt_buf_t *out)
{
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "role", dg_role_name(role), false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", participant->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "present", participant->present, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int dg_append_edges_json(const dg_room_t *room, lt_buf_t *out)
{
    int row;
    int col;
    bool first = true;
    int rc = lt_buf_append_cstr(out, "\"edges\":[");

    for (row = 0; rc == 0 && row <= room->boxes_h; row++) {
        for (col = 0; rc == 0 && col < room->boxes_w; col++) {
            if (room->h_edges[row][col]) {
                if (!first) {
                    rc = lt_buf_append_cstr(out, ",");
                }
                first = false;
                rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"dir\":\"h\",\"row\":%d,\"col\":%d}", row, col);
            }
        }
    }
    for (row = 0; rc == 0 && row < room->boxes_h; row++) {
        for (col = 0; rc == 0 && col <= room->boxes_w; col++) {
            if (room->v_edges[row][col]) {
                if (!first) {
                    rc = lt_buf_append_cstr(out, ",");
                }
                first = false;
                rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"dir\":\"v\",\"row\":%d,\"col\":%d}", row, col);
            }
        }
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

static int dg_append_boxes_json(const dg_room_t *room, lt_buf_t *out)
{
    int row;
    int col;
    bool first = true;
    int rc = lt_buf_append_cstr(out, "\"boxes\":[");

    for (row = 0; rc == 0 && row < room->boxes_h; row++) {
        for (col = 0; rc == 0 && col < room->boxes_w; col++) {
            if (room->boxes[row][col] != 0u) {
                if (!first) {
                    rc = lt_buf_append_cstr(out, ",");
                }
                first = false;
                rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"row\":%d,\"col\":%d,\"owner\":\"%s\"}",
                                                    row, col,
                                                    dg_role_name((dg_role_t)room->boxes[row][col]));
            }
        }
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

int dg_room_snapshot_json(const dg_room_t *room, const char *viewer_token, lt_buf_t *out)
{
    dg_role_t viewer_role;
    int rc;
    size_t i;

    if (room == NULL || out == NULL) {
        return -EINVAL;
    }
    viewer_role = dg_room_role_for_token(room, viewer_token);
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", dg_room_state_name(room->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "boxes_w", room->boxes_w, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "boxes_h", room->boxes_h, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "version", (int64_t)room->version, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "turn", dg_role_name(room->turn), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "winner", dg_role_name(room->winner), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "viewer_role", dg_role_name(viewer_role), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "score_p1", room->score[0], true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "score_p2", room->score[1], true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"players\":[");
    rc = rc != 0 ? rc : dg_append_participant_json(&room->players[0], DG_ROLE_P1, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : dg_append_participant_json(&room->players[1], DG_ROLE_P2, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "],\"spectators\":[");
    for (i = 0u; rc == 0 && i < room->spectator_count; i++) {
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : dg_append_participant_json(&room->spectators[i], DG_ROLE_SPECTATOR, out);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "],");
    rc = rc != 0 ? rc : dg_append_edges_json(room, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : dg_append_boxes_json(room, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int dg_manager_rooms_json(const dg_manager_t *manager, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"rooms\":[");
    for (i = 0u; rc == 0 && i < manager->room_count; i++) {
        const dg_room_t *room = &manager->rooms[i];
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", dg_room_state_name(room->state), true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "boxes_w", room->boxes_w, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "boxes_h", room->boxes_h, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "score_p1", room->score[0], true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "score_p2", room->score[1], true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}
