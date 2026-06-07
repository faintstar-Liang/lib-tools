#ifndef TR_CORE_H
#define TR_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/prng.h>

#define TR_VERSION "0.1.0"
#define TR_MAX_ROOMS 64
#define TR_MAX_PLAYERS 8
#define TR_MAX_SPECTATORS 16
#define TR_ROOM_ID_LEN 17
#define TR_TOKEN_LEN 33
#define TR_MAX_NAME 64
#define TR_FIELD_W 800
#define TR_FIELD_H 520
#define TR_CELL_SIZE 4
#define TR_GRID_W (TR_FIELD_W / TR_CELL_SIZE)
#define TR_GRID_H (TR_FIELD_H / TR_CELL_SIZE)
#define TR_GOAL_SCORE 5
#define TR_SIM_HZ 30
#define TR_SNAPSHOT_HZ 10

typedef enum tr_role {
    TR_ROLE_NONE = 0,
    TR_ROLE_PLAYER = 1,
    TR_ROLE_SPECTATOR = 2
} tr_role_t;

typedef enum tr_room_state {
    TR_ROOM_LOBBY = 0,
    TR_ROOM_PLAYING = 1,
    TR_ROOM_ROUND_OVER = 2,
    TR_ROOM_FINISHED = 3
} tr_room_state_t;

typedef struct tr_participant {
    char token[TR_TOKEN_LEN];
    char name[TR_MAX_NAME];
    bool present;
} tr_participant_t;

typedef struct tr_player {
    tr_participant_t participant;
    bool ready;
    bool alive;
    int score;
    double x;
    double y;
    double angle;
    int turn;
    int gap_ticks;
    int next_gap_ticks;
    uint32_t color;
} tr_player_t;

typedef struct tr_step_result {
    bool changed;
    bool round_started;
    bool round_ended;
    bool game_finished;
    int round_winner;
    int game_winner;
} tr_step_result_t;

typedef struct tr_room {
    char id[TR_ROOM_ID_LEN];
    char name[TR_MAX_NAME];
    char join_token[TR_TOKEN_LEN];
    tr_room_state_t state;
    tr_player_t players[TR_MAX_PLAYERS];
    tr_participant_t spectators[TR_MAX_SPECTATORS];
    size_t spectator_count;
    unsigned char grid[TR_GRID_H][TR_GRID_W];
    lt_prng_t prng;
    uint64_t seed;
    uint64_t version;
    int round;
    int round_winner;
    int game_winner;
    int64_t created_ms;
    int64_t updated_ms;
    int64_t last_empty_ms;
} tr_room_t;

typedef struct tr_manager {
    tr_room_t rooms[TR_MAX_ROOMS];
    size_t room_count;
} tr_manager_t;

void tr_manager_init(tr_manager_t *manager);
int tr_room_create(tr_manager_t *manager, const char *name, tr_room_t **out_room);
tr_room_t *tr_room_find(tr_manager_t *manager, const char *room_id);
bool tr_room_token_valid(const tr_room_t *room, const char *token);
tr_role_t tr_room_role_for_token(const tr_room_t *room, const char *token);
int tr_room_player_for_token(const tr_room_t *room, const char *token);
int tr_room_join(tr_room_t *room, const char *join_token, const char *name,
                 char out_session_token[TR_TOKEN_LEN], tr_role_t *out_role, int *out_player_index);
int tr_room_set_ready(tr_room_t *room, const char *session_token, bool ready, int64_t now_ms,
                      tr_step_result_t *out_result);
int tr_room_set_input(tr_room_t *room, const char *session_token, int turn);
int tr_room_set_name(tr_room_t *room, const char *session_token, const char *name);
int tr_room_step(tr_room_t *room, int64_t now_ms, uint32_t dt_ms, tr_step_result_t *out_result);
int tr_room_snapshot_json(const tr_room_t *room, const char *viewer_token, lt_buf_t *out);
int tr_manager_rooms_json(const tr_manager_t *manager, lt_buf_t *out);
const char *tr_room_state_name(tr_room_state_t state);
const char *tr_role_name(tr_role_t role);
const char *tr_player_id(int player_index);

#endif
