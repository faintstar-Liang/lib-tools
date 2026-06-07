#include "tr_core.h"

#include <tools/base64.h>
#include <tools/json.h>
#include <tools/random.h>
#include <tools/time.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define TR_PI 3.14159265358979323846
#define TR_SPEED_PX_PER_SEC 120.0
#define TR_TURN_RAD_PER_SEC TR_PI
#define TR_MAX_PATH_CELLS 32

typedef struct tr_cell {
    int x;
    int y;
} tr_cell_t;

typedef struct tr_pending_move {
    bool active;
    bool crashed;
    bool draw;
    double x;
    double y;
    double angle;
    tr_cell_t cells[TR_MAX_PATH_CELLS];
    size_t cell_count;
} tr_pending_move_t;

static const uint32_t tr_colors[TR_MAX_PLAYERS] = {
    0x28d6c6u, 0xff6b6bu, 0xffd166u, 0x7c9cffu,
    0x95e06cu, 0xf78bd1u, 0xff9f40u, 0xb7a2ffu
};

static void tr_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

static bool tr_player_active(const tr_player_t *player)
{
    return player != NULL && player->participant.token[0] != '\0';
}

static size_t tr_active_player_count(const tr_room_t *room)
{
    size_t i;
    size_t count = 0u;

    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (tr_player_active(&room->players[i])) {
            count++;
        }
    }
    return count;
}

static size_t tr_ready_player_count(const tr_room_t *room)
{
    size_t i;
    size_t count = 0u;

    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (tr_player_active(&room->players[i]) && room->players[i].ready) {
            count++;
        }
    }
    return count;
}

static int tr_make_token(char out[TR_TOKEN_LEN])
{
    return lt_random_hex(out, TR_TOKEN_LEN, 16u);
}

static int tr_make_unique_id(tr_manager_t *manager, char out[TR_ROOM_ID_LEN])
{
    int tries;

    for (tries = 0; tries < 16; tries++) {
        if (lt_random_hex(out, TR_ROOM_ID_LEN, 8u) != 0) {
            return -EIO;
        }
        if (tr_room_find(manager, out) == NULL) {
            return 0;
        }
    }
    return -EEXIST;
}

void tr_manager_init(tr_manager_t *manager)
{
    if (manager != NULL) {
        memset(manager, 0, sizeof(*manager));
    }
}

const char *tr_room_state_name(tr_room_state_t state)
{
    switch (state) {
    case TR_ROOM_LOBBY:
        return "lobby";
    case TR_ROOM_PLAYING:
        return "playing";
    case TR_ROOM_ROUND_OVER:
        return "round_over";
    case TR_ROOM_FINISHED:
        return "finished";
    default:
        return "unknown";
    }
}

const char *tr_role_name(tr_role_t role)
{
    switch (role) {
    case TR_ROLE_PLAYER:
        return "player";
    case TR_ROLE_SPECTATOR:
        return "spectator";
    case TR_ROLE_NONE:
    default:
        return "none";
    }
}

const char *tr_player_id(int player_index)
{
    static const char *ids[TR_MAX_PLAYERS] = {
        "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8"
    };

    if (player_index < 0 || player_index >= TR_MAX_PLAYERS) {
        return "none";
    }
    return ids[player_index];
}

int tr_room_create(tr_manager_t *manager, const char *name, tr_room_t **out_room)
{
    tr_room_t *room;
    uint64_t seed = 0u;
    int rc;

    if (manager == NULL || out_room == NULL) {
        return -EINVAL;
    }
    *out_room = NULL;
    if (manager->room_count >= TR_MAX_ROOMS) {
        return -ENOSPC;
    }
    room = &manager->rooms[manager->room_count];
    memset(room, 0, sizeof(*room));
    rc = tr_make_unique_id(manager, room->id);
    rc = rc != 0 ? rc : tr_make_token(room->join_token);
    rc = rc != 0 ? rc : tr_make_token(room->players[0].participant.token);
    if (rc != 0) {
        memset(room, 0, sizeof(*room));
        return rc;
    }
    (void)lt_random_bytes(&seed, sizeof(seed));
    room->seed = seed == 0u ? 0x7a1d5eedULL : seed;
    lt_prng_seed(&room->prng, room->seed);
    tr_copy(room->name, sizeof(room->name), name != NULL && name[0] != '\0' ? name : "Trail Room");
    tr_copy(room->players[0].participant.name, sizeof(room->players[0].participant.name), "Player 1");
    room->players[0].participant.present = true;
    room->players[0].color = tr_colors[0];
    room->state = TR_ROOM_LOBBY;
    room->round_winner = -1;
    room->game_winner = -1;
    room->version = 1u;
    room->created_ms = lt_time_wall_ms();
    room->updated_ms = room->created_ms;
    manager->room_count++;
    *out_room = room;
    return 0;
}

tr_room_t *tr_room_find(tr_manager_t *manager, const char *room_id)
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

int tr_room_player_for_token(const tr_room_t *room, const char *token)
{
    size_t i;

    if (room == NULL || token == NULL || token[0] == '\0') {
        return -1;
    }
    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (tr_player_active(&room->players[i]) &&
            strcmp(room->players[i].participant.token, token) == 0) {
            return (int)i;
        }
    }
    return -1;
}

tr_role_t tr_room_role_for_token(const tr_room_t *room, const char *token)
{
    size_t i;

    if (room == NULL || token == NULL || token[0] == '\0') {
        return TR_ROLE_NONE;
    }
    if (tr_room_player_for_token(room, token) >= 0) {
        return TR_ROLE_PLAYER;
    }
    for (i = 0u; i < room->spectator_count; i++) {
        if (strcmp(room->spectators[i].token, token) == 0) {
            return TR_ROLE_SPECTATOR;
        }
    }
    if (strcmp(room->join_token, token) == 0) {
        return TR_ROLE_SPECTATOR;
    }
    return TR_ROLE_NONE;
}

bool tr_room_token_valid(const tr_room_t *room, const char *token)
{
    return tr_room_role_for_token(room, token) != TR_ROLE_NONE;
}

int tr_room_join(tr_room_t *room, const char *join_token, const char *name,
                 char out_session_token[TR_TOKEN_LEN], tr_role_t *out_role, int *out_player_index)
{
    tr_participant_t *participant;
    tr_role_t role;
    int player_index = -1;
    size_t i;
    int rc;

    if (room == NULL || join_token == NULL || out_session_token == NULL ||
        strcmp(room->join_token, join_token) != 0) {
        return -EACCES;
    }
    if (room->state == TR_ROOM_FINISHED) {
        return -ESTALE;
    }
    participant = NULL;
    role = TR_ROLE_SPECTATOR;
    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (!tr_player_active(&room->players[i])) {
            participant = &room->players[i].participant;
            role = TR_ROLE_PLAYER;
            player_index = (int)i;
            room->players[i].color = tr_colors[i];
            break;
        }
    }
    if (participant == NULL) {
        if (room->spectator_count >= TR_MAX_SPECTATORS) {
            return -ENOSPC;
        }
        participant = &room->spectators[room->spectator_count++];
    }
    memset(participant, 0, sizeof(*participant));
    rc = tr_make_token(participant->token);
    if (rc != 0) {
        if (role == TR_ROLE_SPECTATOR && room->spectator_count > 0u) {
            room->spectator_count--;
        }
        return rc;
    }
    tr_copy(participant->name, TR_MAX_NAME,
            name != NULL && name[0] != '\0' ? name :
            (role == TR_ROLE_PLAYER ? "Player" : "Spectator"));
    participant->present = true;
    tr_copy(out_session_token, TR_TOKEN_LEN, participant->token);
    if (out_role != NULL) {
        *out_role = role;
    }
    if (out_player_index != NULL) {
        *out_player_index = player_index;
    }
    room->version++;
    room->updated_ms = lt_time_wall_ms();
    return 0;
}

static void tr_step_result_clear(tr_step_result_t *result)
{
    if (result != NULL) {
        memset(result, 0, sizeof(*result));
        result->round_winner = -1;
        result->game_winner = -1;
    }
}

static void tr_room_mark_cell(tr_room_t *room, int player_index, int gx, int gy)
{
    if (gx >= 0 && gx < TR_GRID_W && gy >= 0 && gy < TR_GRID_H) {
        room->grid[gy][gx] = (unsigned char)(player_index + 1);
    }
}

static int tr_room_random_range(tr_room_t *room, uint32_t min_value, uint32_t max_value)
{
    uint32_t value = min_value;

    (void)lt_prng_range(&room->prng, min_value, max_value, &value);
    return (int)value;
}

static void tr_room_start_round(tr_room_t *room, int64_t now_ms, tr_step_result_t *result)
{
    size_t active = tr_active_player_count(room);
    size_t ordinal = 0u;
    double offset;
    size_t i;

    memset(room->grid, 0, sizeof(room->grid));
    offset = (double)tr_room_random_range(room, 0u, 6283u) / 1000.0;
    room->round++;
    room->round_winner = -1;
    room->state = TR_ROOM_PLAYING;
    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        tr_player_t *player = &room->players[i];
        if (!tr_player_active(player)) {
            continue;
        }
        {
            double theta = offset + (2.0 * TR_PI * (double)ordinal / (double)active);
            double radius = 170.0;
            int gx;
            int gy;

            player->alive = true;
            player->turn = 0;
            player->angle = theta + TR_PI / 2.0;
            player->x = (double)TR_FIELD_W / 2.0 + cos(theta) * radius;
            player->y = (double)TR_FIELD_H / 2.0 + sin(theta) * radius;
            player->gap_ticks = 0;
            player->next_gap_ticks = tr_room_random_range(room, 60u, 140u);
            gx = (int)(player->x / (double)TR_CELL_SIZE);
            gy = (int)(player->y / (double)TR_CELL_SIZE);
            tr_room_mark_cell(room, (int)i, gx, gy);
        }
        ordinal++;
    }
    room->version++;
    room->updated_ms = now_ms;
    if (result != NULL) {
        result->changed = true;
        result->round_started = true;
    }
}

static bool tr_room_maybe_start(tr_room_t *room, int64_t now_ms, tr_step_result_t *result)
{
    size_t active = tr_active_player_count(room);

    if ((room->state == TR_ROOM_LOBBY || room->state == TR_ROOM_ROUND_OVER) &&
        active >= 2u && tr_ready_player_count(room) == active) {
        tr_room_start_round(room, now_ms, result);
        return true;
    }
    return false;
}

int tr_room_set_ready(tr_room_t *room, const char *session_token, bool ready, int64_t now_ms,
                      tr_step_result_t *out_result)
{
    int index;

    tr_step_result_clear(out_result);
    index = tr_room_player_for_token(room, session_token);
    if (index < 0) {
        return -EACCES;
    }
    if (room->state == TR_ROOM_PLAYING || room->state == TR_ROOM_FINISHED) {
        return -EINVAL;
    }
    room->players[index].ready = ready;
    room->version++;
    room->updated_ms = now_ms;
    if (out_result != NULL) {
        out_result->changed = true;
    }
    (void)tr_room_maybe_start(room, now_ms, out_result);
    return 0;
}

int tr_room_set_input(tr_room_t *room, const char *session_token, int turn)
{
    int index;

    index = tr_room_player_for_token(room, session_token);
    if (index < 0) {
        return -EACCES;
    }
    if (turn < -1 || turn > 1) {
        return -EINVAL;
    }
    room->players[index].turn = turn;
    return 0;
}

int tr_room_set_name(tr_room_t *room, const char *session_token, const char *name)
{
    int index;
    size_t i;

    if (room == NULL || session_token == NULL || name == NULL || name[0] == '\0') {
        return -EINVAL;
    }
    index = tr_room_player_for_token(room, session_token);
    if (index >= 0) {
        tr_copy(room->players[index].participant.name, sizeof(room->players[index].participant.name), name);
        room->version++;
        return 0;
    }
    for (i = 0u; i < room->spectator_count; i++) {
        if (strcmp(room->spectators[i].token, session_token) == 0) {
            tr_copy(room->spectators[i].name, sizeof(room->spectators[i].name), name);
            room->version++;
            return 0;
        }
    }
    return -EACCES;
}

static int tr_grid_x(double x)
{
    return (int)(x / (double)TR_CELL_SIZE);
}

static int tr_grid_y(double y)
{
    return (int)(y / (double)TR_CELL_SIZE);
}

static bool tr_cell_inside(int gx, int gy)
{
    return gx >= 0 && gx < TR_GRID_W && gy >= 0 && gy < TR_GRID_H;
}

static int tr_abs_i(int value)
{
    return value < 0 ? -value : value;
}

static int tr_build_path(int x0, int y0, int x1, int y1, tr_cell_t *cells,
                         size_t cell_capacity, size_t *out_count)
{
    int dx;
    int dy;
    int sx;
    int sy;
    int err;
    int x = x0;
    int y = y0;
    size_t count = 0u;

    if (cells == NULL || out_count == NULL) {
        return -EINVAL;
    }
    dx = tr_abs_i(x1 - x0);
    dy = -tr_abs_i(y1 - y0);
    sx = x0 < x1 ? 1 : -1;
    sy = y0 < y1 ? 1 : -1;
    err = dx + dy;
    while (x != x1 || y != y1) {
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y += sy;
        }
        if (count >= cell_capacity) {
            return -ENOSPC;
        }
        cells[count].x = x;
        cells[count].y = y;
        count++;
    }
    *out_count = count;
    return 0;
}

static bool tr_path_contains(const tr_pending_move_t *move, int gx, int gy)
{
    size_t i;

    for (i = 0u; i < move->cell_count; i++) {
        if (move->cells[i].x == gx && move->cells[i].y == gy) {
            return true;
        }
    }
    return false;
}

static bool tr_paths_collide(const tr_pending_move_t *a, const tr_pending_move_t *b)
{
    size_t i;

    for (i = 0u; i < a->cell_count; i++) {
        if (tr_path_contains(b, a->cells[i].x, a->cells[i].y)) {
            return true;
        }
    }
    return false;
}

static bool tr_player_should_draw(tr_room_t *room, tr_player_t *player)
{
    if (player->gap_ticks > 0) {
        player->gap_ticks--;
        return false;
    }
    if (player->next_gap_ticks <= 0) {
        player->gap_ticks = tr_room_random_range(room, 3u, 7u);
        player->next_gap_ticks = tr_room_random_range(room, 80u, 160u);
        return false;
    }
    player->next_gap_ticks--;
    return true;
}

static void tr_room_finish_round(tr_room_t *room, int survivor, int64_t now_ms, tr_step_result_t *result)
{
    size_t i;

    room->round_winner = survivor;
    if (survivor >= 0) {
        room->players[survivor].score++;
    }
    if (survivor >= 0 && room->players[survivor].score >= TR_GOAL_SCORE) {
        room->state = TR_ROOM_FINISHED;
        room->game_winner = survivor;
        if (result != NULL) {
            result->game_finished = true;
            result->game_winner = survivor;
        }
    } else {
        room->state = TR_ROOM_ROUND_OVER;
    }
    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (tr_player_active(&room->players[i])) {
            room->players[i].ready = false;
            room->players[i].turn = 0;
        }
    }
    room->version++;
    room->updated_ms = now_ms;
    if (result != NULL) {
        result->changed = true;
        result->round_ended = true;
        result->round_winner = survivor;
    }
}

int tr_room_step(tr_room_t *room, int64_t now_ms, uint32_t dt_ms, tr_step_result_t *out_result)
{
    tr_pending_move_t moves[TR_MAX_PLAYERS];
    double dt;
    size_t i;
    size_t j;
    int alive_count = 0;
    int survivor = -1;

    tr_step_result_clear(out_result);
    if (room == NULL) {
        return -EINVAL;
    }
    if (room->state != TR_ROOM_PLAYING) {
        return 0;
    }
    memset(moves, 0, sizeof(moves));
    dt = (double)dt_ms / 1000.0;
    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        tr_player_t *player = &room->players[i];
        tr_pending_move_t *move = &moves[i];
        int old_gx;
        int old_gy;
        int new_gx;
        int new_gy;
        size_t k;

        if (!tr_player_active(player) || !player->alive) {
            continue;
        }
        move->active = true;
        move->draw = tr_player_should_draw(room, player);
        move->angle = player->angle + (double)player->turn * TR_TURN_RAD_PER_SEC * dt;
        move->x = player->x + cos(move->angle) * TR_SPEED_PX_PER_SEC * dt;
        move->y = player->y + sin(move->angle) * TR_SPEED_PX_PER_SEC * dt;
        old_gx = tr_grid_x(player->x);
        old_gy = tr_grid_y(player->y);
        new_gx = tr_grid_x(move->x);
        new_gy = tr_grid_y(move->y);
        if (move->x < 0.0 || move->x >= (double)TR_FIELD_W ||
            move->y < 0.0 || move->y >= (double)TR_FIELD_H ||
            !tr_cell_inside(new_gx, new_gy) ||
            tr_build_path(old_gx, old_gy, new_gx, new_gy, move->cells,
                          TR_MAX_PATH_CELLS, &move->cell_count) != 0) {
            move->crashed = true;
            continue;
        }
        for (k = 0u; k < move->cell_count; k++) {
            int gx = move->cells[k].x;
            int gy = move->cells[k].y;
            if (!tr_cell_inside(gx, gy) || room->grid[gy][gx] != 0u) {
                move->crashed = true;
                break;
            }
        }
    }

    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (!moves[i].active || moves[i].crashed) {
            continue;
        }
        for (j = i + 1u; j < TR_MAX_PLAYERS; j++) {
            if (moves[j].active && !moves[j].crashed && tr_paths_collide(&moves[i], &moves[j])) {
                moves[i].crashed = true;
                moves[j].crashed = true;
            }
        }
    }

    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        tr_player_t *player = &room->players[i];
        tr_pending_move_t *move = &moves[i];
        size_t k;

        if (!move->active) {
            continue;
        }
        if (move->crashed) {
            player->alive = false;
            if (out_result != NULL) {
                out_result->changed = true;
            }
            continue;
        }
        player->x = move->x;
        player->y = move->y;
        player->angle = move->angle;
        if (move->draw) {
            for (k = 0u; k < move->cell_count; k++) {
                tr_room_mark_cell(room, (int)i, move->cells[k].x, move->cells[k].y);
            }
        }
    }

    for (i = 0u; i < TR_MAX_PLAYERS; i++) {
        if (tr_player_active(&room->players[i]) && room->players[i].alive) {
            alive_count++;
            survivor = (int)i;
        }
    }
    if (alive_count <= 1) {
        tr_room_finish_round(room, survivor, now_ms, out_result);
    }
    return 0;
}

static int tr_append_player_json(const tr_room_t *room, int index, lt_buf_t *out)
{
    const tr_player_t *player = &room->players[index];
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", tr_player_id(index), false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", player->participant.name, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "ready", player->ready, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "alive", player->alive, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "score", player->score, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"x\":%.2f,\"y\":%.2f,\"angle\":%.5f",
                                       player->x, player->y, player->angle);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"color\":\"#%06x\"", (unsigned)player->color);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int tr_room_snapshot_json(const tr_room_t *room, const char *viewer_token, lt_buf_t *out)
{
    char grid_b64[((TR_GRID_W * TR_GRID_H + 2u) / 3u) * 4u + 1u];
    int viewer_index;
    tr_role_t viewer_role;
    size_t i;
    bool comma = false;
    int rc;

    if (room == NULL || out == NULL) {
        return -EINVAL;
    }
    viewer_role = tr_room_role_for_token(room, viewer_token);
    viewer_index = tr_room_player_for_token(room, viewer_token);
    rc = lt_base64_encode(room->grid, sizeof(room->grid), grid_b64, sizeof(grid_b64));
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", tr_room_state_name(room->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "version", (int64_t)room->version, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "viewer_role", tr_role_name(viewer_role), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "viewer_player_id", tr_player_id(viewer_index), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "field_w", TR_FIELD_W, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "field_h", TR_FIELD_H, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "grid_w", TR_GRID_W, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "grid_h", TR_GRID_H, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "cell_size", TR_CELL_SIZE, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "goal_score", TR_GOAL_SCORE, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "round", room->round, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "round_winner", tr_player_id(room->round_winner), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "game_winner", tr_player_id(room->game_winner), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "server_time_ms", lt_time_wall_ms(), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "spectators", (int64_t)room->spectator_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "grid_b64", grid_b64, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"players\":[");
    for (i = 0u; rc == 0 && i < TR_MAX_PLAYERS; i++) {
        if (!tr_player_active(&room->players[i])) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : tr_append_player_json(room, (int)i, out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int tr_manager_rooms_json(const tr_manager_t *manager, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"rooms\":[");
    for (i = 0u; rc == 0 && i < manager->room_count; i++) {
        const tr_room_t *room = &manager->rooms[i];
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", tr_room_state_name(room->state), true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "players", (int64_t)tr_active_player_count(room), true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "spectators", (int64_t)room->spectator_count, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}
