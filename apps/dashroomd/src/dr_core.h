#ifndef DR_CORE_H
#define DR_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/prng.h>

#define DR_VERSION "0.1.0"
#define DR_MAX_ROOMS 64
#define DR_MAX_PLAYERS 8
#define DR_MAX_SPECTATORS 16
#define DR_MAX_PROJECTILES 96
#define DR_MAX_PICKUPS 16
#define DR_ROOM_ID_LEN 17
#define DR_TOKEN_LEN 33
#define DR_MAX_NAME 64
#define DR_FIELD_W 960
#define DR_FIELD_H 600
#define DR_GOAL_SCORE 7
#define DR_SIM_HZ 30
#define DR_SNAPSHOT_HZ 10

typedef enum dr_role {
    DR_ROLE_NONE = 0,
    DR_ROLE_PLAYER = 1,
    DR_ROLE_SPECTATOR = 2
} dr_role_t;

typedef enum dr_room_state {
    DR_ROOM_LOBBY = 0,
    DR_ROOM_PLAYING = 1,
    DR_ROOM_ROUND_OVER = 2,
    DR_ROOM_FINISHED = 3
} dr_room_state_t;

typedef enum dr_pickup_type {
    DR_PICKUP_HEALTH = 1,
    DR_PICKUP_ENERGY = 2,
    DR_PICKUP_RAPID = 3
} dr_pickup_type_t;

typedef struct dr_participant {
    char token[DR_TOKEN_LEN];
    char name[DR_MAX_NAME];
    bool present;
} dr_participant_t;

typedef struct dr_input {
    double move_x;
    double move_y;
    double aim;
    bool fire;
    bool dash;
} dr_input_t;

typedef struct dr_player {
    dr_participant_t participant;
    bool ready;
    bool alive;
    int score;
    int kills;
    int hp;
    double energy;
    double x;
    double y;
    double aim;
    dr_input_t input;
    int fire_cooldown_ms;
    int dash_cooldown_ms;
    int invuln_ms;
    int dash_ms;
    uint32_t dash_hits;
    int rapid_ms;
    int last_hit_by;
    uint32_t color;
} dr_player_t;

typedef struct dr_projectile {
    bool active;
    int owner;
    double x;
    double y;
    double vx;
    double vy;
    int ttl_ms;
    int damage;
} dr_projectile_t;

typedef struct dr_pickup {
    bool active;
    dr_pickup_type_t type;
    double x;
    double y;
} dr_pickup_t;

typedef struct dr_step_result {
    bool changed;
    bool round_started;
    bool round_ended;
    bool game_finished;
    int round_winner;
    int game_winner;
} dr_step_result_t;

typedef struct dr_room {
    char id[DR_ROOM_ID_LEN];
    char name[DR_MAX_NAME];
    char join_token[DR_TOKEN_LEN];
    dr_room_state_t state;
    dr_player_t players[DR_MAX_PLAYERS];
    dr_participant_t spectators[DR_MAX_SPECTATORS];
    size_t spectator_count;
    dr_projectile_t projectiles[DR_MAX_PROJECTILES];
    dr_pickup_t pickups[DR_MAX_PICKUPS];
    lt_prng_t prng;
    uint64_t seed;
    uint64_t version;
    int round;
    int round_winner;
    int game_winner;
    int pickup_spawn_ms;
    int64_t created_ms;
    int64_t updated_ms;
    int64_t last_empty_ms;
} dr_room_t;

typedef struct dr_manager {
    dr_room_t rooms[DR_MAX_ROOMS];
    size_t room_count;
} dr_manager_t;

void dr_manager_init(dr_manager_t *manager);
int dr_room_create(dr_manager_t *manager, const char *name, dr_room_t **out_room);
dr_room_t *dr_room_find(dr_manager_t *manager, const char *room_id);
bool dr_room_token_valid(const dr_room_t *room, const char *token);
dr_role_t dr_room_role_for_token(const dr_room_t *room, const char *token);
int dr_room_player_for_token(const dr_room_t *room, const char *token);
int dr_room_join(dr_room_t *room, const char *join_token, const char *name,
                 char out_session_token[DR_TOKEN_LEN], dr_role_t *out_role, int *out_player_index);
int dr_room_set_ready(dr_room_t *room, const char *session_token, bool ready, int64_t now_ms,
                      dr_step_result_t *out_result);
int dr_room_set_input(dr_room_t *room, const char *session_token, double move_x, double move_y,
                      double aim, bool fire, bool dash);
int dr_room_set_name(dr_room_t *room, const char *session_token, const char *name);
int dr_room_step(dr_room_t *room, int64_t now_ms, uint32_t dt_ms, dr_step_result_t *out_result);
int dr_room_snapshot_json(const dr_room_t *room, const char *viewer_token, lt_buf_t *out);
int dr_manager_rooms_json(const dr_manager_t *manager, lt_buf_t *out);
const char *dr_room_state_name(dr_room_state_t state);
const char *dr_role_name(dr_role_t role);
const char *dr_player_id(int player_index);
const char *dr_pickup_type_name(dr_pickup_type_t type);

#endif
