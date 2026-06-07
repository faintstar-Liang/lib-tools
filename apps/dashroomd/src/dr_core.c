#include "dr_core.h"

#include <tools/json.h>
#include <tools/random.h>
#include <tools/time.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define DR_PI 3.14159265358979323846
#define DR_PLAYER_RADIUS 14.0
#define DR_PROJECTILE_RADIUS 5.0
#define DR_PICKUP_RADIUS 13.0
#define DR_PLAYER_SPEED 220.0
#define DR_DASH_DISTANCE 84.0
#define DR_DASH_COST 35.0
#define DR_DASH_COOLDOWN_MS 900
#define DR_DASH_ACTIVE_MS 180
#define DR_DASH_INVULN_MS 230
#define DR_DASH_DAMAGE 28
#define DR_DASH_KNOCKBACK 72.0
#define DR_MAX_HP 100
#define DR_MAX_ENERGY 100.0
#define DR_ENERGY_REGEN_PER_SEC 18.0
#define DR_PROJECTILE_SPEED 460.0
#define DR_PROJECTILE_DAMAGE 35
#define DR_PROJECTILE_TTL_MS 1400
#define DR_FIRE_COOLDOWN_MS 340
#define DR_RAPID_FIRE_COOLDOWN_MS 140
#define DR_RAPID_DURATION_MS 5000

static const uint32_t dr_colors[DR_MAX_PLAYERS] = {
    0x28d6c6u, 0xff6b6bu, 0xffd166u, 0x7c9cffu,
    0x95e06cu, 0xf78bd1u, 0xff9f40u, 0xb7a2ffu
};

static void dr_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

static double dr_clamp(double value, double min_value, double max_value)
{
    if (value < min_value) {
        return min_value;
    }
    if (value > max_value) {
        return max_value;
    }
    return value;
}

static int dr_sub_ms(int value, uint32_t dt_ms)
{
    return value <= (int)dt_ms ? 0 : value - (int)dt_ms;
}

static double dr_dist2(double ax, double ay, double bx, double by)
{
    double dx = ax - bx;
    double dy = ay - by;

    return dx * dx + dy * dy;
}

static bool dr_player_active(const dr_player_t *player)
{
    return player != NULL && player->participant.token[0] != '\0';
}

static size_t dr_active_player_count(const dr_room_t *room)
{
    size_t i;
    size_t count = 0u;

    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (dr_player_active(&room->players[i])) {
            count++;
        }
    }
    return count;
}

static size_t dr_ready_player_count(const dr_room_t *room)
{
    size_t i;
    size_t count = 0u;

    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (dr_player_active(&room->players[i]) && room->players[i].ready) {
            count++;
        }
    }
    return count;
}

static int dr_make_token(char out[DR_TOKEN_LEN])
{
    return lt_random_hex(out, DR_TOKEN_LEN, 16u);
}

static int dr_make_unique_id(dr_manager_t *manager, char out[DR_ROOM_ID_LEN])
{
    int tries;

    for (tries = 0; tries < 16; tries++) {
        if (lt_random_hex(out, DR_ROOM_ID_LEN, 8u) != 0) {
            return -EIO;
        }
        if (dr_room_find(manager, out) == NULL) {
            return 0;
        }
    }
    return -EEXIST;
}

void dr_manager_init(dr_manager_t *manager)
{
    if (manager != NULL) {
        memset(manager, 0, sizeof(*manager));
    }
}

const char *dr_room_state_name(dr_room_state_t state)
{
    switch (state) {
    case DR_ROOM_LOBBY:
        return "lobby";
    case DR_ROOM_PLAYING:
        return "playing";
    case DR_ROOM_ROUND_OVER:
        return "round_over";
    case DR_ROOM_FINISHED:
        return "finished";
    default:
        return "unknown";
    }
}

const char *dr_role_name(dr_role_t role)
{
    switch (role) {
    case DR_ROLE_PLAYER:
        return "player";
    case DR_ROLE_SPECTATOR:
        return "spectator";
    case DR_ROLE_NONE:
    default:
        return "none";
    }
}

const char *dr_player_id(int player_index)
{
    static const char *ids[DR_MAX_PLAYERS] = {
        "p1", "p2", "p3", "p4", "p5", "p6", "p7", "p8"
    };

    if (player_index < 0 || player_index >= DR_MAX_PLAYERS) {
        return "none";
    }
    return ids[player_index];
}

const char *dr_pickup_type_name(dr_pickup_type_t type)
{
    switch (type) {
    case DR_PICKUP_HEALTH:
        return "health";
    case DR_PICKUP_ENERGY:
        return "energy";
    case DR_PICKUP_RAPID:
        return "rapid";
    default:
        return "unknown";
    }
}

int dr_room_create(dr_manager_t *manager, const char *name, dr_room_t **out_room)
{
    dr_room_t *room;
    uint64_t seed = 0u;
    int rc;

    if (manager == NULL || out_room == NULL) {
        return -EINVAL;
    }
    *out_room = NULL;
    if (manager->room_count >= DR_MAX_ROOMS) {
        return -ENOSPC;
    }
    room = &manager->rooms[manager->room_count];
    memset(room, 0, sizeof(*room));
    rc = dr_make_unique_id(manager, room->id);
    rc = rc != 0 ? rc : dr_make_token(room->join_token);
    rc = rc != 0 ? rc : dr_make_token(room->players[0].participant.token);
    if (rc != 0) {
        memset(room, 0, sizeof(*room));
        return rc;
    }
    (void)lt_random_bytes(&seed, sizeof(seed));
    room->seed = seed == 0u ? 0xda5a11ULL : seed;
    lt_prng_seed(&room->prng, room->seed);
    dr_copy(room->name, sizeof(room->name), name != NULL && name[0] != '\0' ? name : "Dash Room");
    dr_copy(room->players[0].participant.name, sizeof(room->players[0].participant.name), "Player 1");
    room->players[0].participant.present = true;
    room->players[0].color = dr_colors[0];
    room->players[0].last_hit_by = -1;
    room->state = DR_ROOM_LOBBY;
    room->round_winner = -1;
    room->game_winner = -1;
    room->pickup_spawn_ms = 2500;
    room->version = 1u;
    room->created_ms = lt_time_wall_ms();
    room->updated_ms = room->created_ms;
    manager->room_count++;
    *out_room = room;
    return 0;
}

dr_room_t *dr_room_find(dr_manager_t *manager, const char *room_id)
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

int dr_room_player_for_token(const dr_room_t *room, const char *token)
{
    size_t i;

    if (room == NULL || token == NULL || token[0] == '\0') {
        return -1;
    }
    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (dr_player_active(&room->players[i]) &&
            strcmp(room->players[i].participant.token, token) == 0) {
            return (int)i;
        }
    }
    return -1;
}

dr_role_t dr_room_role_for_token(const dr_room_t *room, const char *token)
{
    size_t i;

    if (room == NULL || token == NULL || token[0] == '\0') {
        return DR_ROLE_NONE;
    }
    if (dr_room_player_for_token(room, token) >= 0) {
        return DR_ROLE_PLAYER;
    }
    for (i = 0u; i < room->spectator_count; i++) {
        if (strcmp(room->spectators[i].token, token) == 0) {
            return DR_ROLE_SPECTATOR;
        }
    }
    if (strcmp(room->join_token, token) == 0) {
        return DR_ROLE_SPECTATOR;
    }
    return DR_ROLE_NONE;
}

bool dr_room_token_valid(const dr_room_t *room, const char *token)
{
    return dr_room_role_for_token(room, token) != DR_ROLE_NONE;
}

int dr_room_join(dr_room_t *room, const char *join_token, const char *name,
                 char out_session_token[DR_TOKEN_LEN], dr_role_t *out_role, int *out_player_index)
{
    dr_participant_t *participant;
    dr_role_t role;
    int player_index = -1;
    size_t i;
    int rc;

    if (room == NULL || join_token == NULL || out_session_token == NULL ||
        strcmp(room->join_token, join_token) != 0) {
        return -EACCES;
    }
    if (room->state == DR_ROOM_FINISHED) {
        return -ESTALE;
    }
    participant = NULL;
    role = DR_ROLE_SPECTATOR;
    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (!dr_player_active(&room->players[i])) {
            participant = &room->players[i].participant;
            role = DR_ROLE_PLAYER;
            player_index = (int)i;
            room->players[i].color = dr_colors[i];
            room->players[i].last_hit_by = -1;
            break;
        }
    }
    if (participant == NULL) {
        if (room->spectator_count >= DR_MAX_SPECTATORS) {
            return -ENOSPC;
        }
        participant = &room->spectators[room->spectator_count++];
    }
    memset(participant, 0, sizeof(*participant));
    rc = dr_make_token(participant->token);
    if (rc != 0) {
        if (role == DR_ROLE_SPECTATOR && room->spectator_count > 0u) {
            room->spectator_count--;
        }
        return rc;
    }
    dr_copy(participant->name, DR_MAX_NAME,
            name != NULL && name[0] != '\0' ? name :
            (role == DR_ROLE_PLAYER ? "Player" : "Spectator"));
    participant->present = true;
    dr_copy(out_session_token, DR_TOKEN_LEN, participant->token);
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

static void dr_step_result_clear(dr_step_result_t *result)
{
    if (result != NULL) {
        memset(result, 0, sizeof(*result));
        result->round_winner = -1;
        result->game_winner = -1;
    }
}

static int dr_room_random_range(dr_room_t *room, uint32_t min_value, uint32_t max_value)
{
    uint32_t value = min_value;

    (void)lt_prng_range(&room->prng, min_value, max_value, &value);
    return (int)value;
}

static double dr_room_random_double(dr_room_t *room, double min_value, double max_value)
{
    double f = 0.0;

    (void)lt_prng_float01(&room->prng, &f);
    return min_value + (max_value - min_value) * f;
}

static void dr_clear_entities(dr_room_t *room)
{
    memset(room->projectiles, 0, sizeof(room->projectiles));
    memset(room->pickups, 0, sizeof(room->pickups));
}

static void dr_spawn_pickup(dr_room_t *room)
{
    size_t i;
    int type;

    for (i = 0u; i < DR_MAX_PICKUPS; i++) {
        if (!room->pickups[i].active) {
            type = dr_room_random_range(room, 1u, 4u);
            room->pickups[i].active = true;
            room->pickups[i].type = (dr_pickup_type_t)type;
            room->pickups[i].x = dr_room_random_double(room, 60.0, (double)DR_FIELD_W - 60.0);
            room->pickups[i].y = dr_room_random_double(room, 60.0, (double)DR_FIELD_H - 60.0);
            return;
        }
    }
}

static void dr_room_start_round(dr_room_t *room, int64_t now_ms, dr_step_result_t *result)
{
    size_t active = dr_active_player_count(room);
    size_t ordinal = 0u;
    double offset;
    size_t i;

    dr_clear_entities(room);
    offset = dr_room_random_double(room, 0.0, 2.0 * DR_PI);
    room->round++;
    room->round_winner = -1;
    room->state = DR_ROOM_PLAYING;
    room->pickup_spawn_ms = 900;
    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        dr_player_t *player = &room->players[i];
        if (!dr_player_active(player)) {
            continue;
        }
        {
            double theta = offset + (2.0 * DR_PI * (double)ordinal / (double)active);
            double radius = active <= 2u ? 190.0 : 220.0;

            player->alive = true;
            player->hp = DR_MAX_HP;
            player->energy = DR_MAX_ENERGY;
            player->x = (double)DR_FIELD_W / 2.0 + cos(theta) * radius;
            player->y = (double)DR_FIELD_H / 2.0 + sin(theta) * radius;
            player->aim = theta + DR_PI;
            memset(&player->input, 0, sizeof(player->input));
            player->input.aim = player->aim;
            player->fire_cooldown_ms = 0;
            player->dash_cooldown_ms = 0;
            player->invuln_ms = 900;
            player->dash_ms = 0;
            player->dash_hits = 0u;
            player->rapid_ms = 0;
            player->last_hit_by = -1;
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

static bool dr_room_maybe_start(dr_room_t *room, int64_t now_ms, dr_step_result_t *result)
{
    size_t active = dr_active_player_count(room);

    if ((room->state == DR_ROOM_LOBBY || room->state == DR_ROOM_ROUND_OVER) &&
        active >= 2u && dr_ready_player_count(room) == active) {
        dr_room_start_round(room, now_ms, result);
        return true;
    }
    return false;
}

int dr_room_set_ready(dr_room_t *room, const char *session_token, bool ready, int64_t now_ms,
                      dr_step_result_t *out_result)
{
    int index;

    dr_step_result_clear(out_result);
    index = dr_room_player_for_token(room, session_token);
    if (index < 0) {
        return -EACCES;
    }
    if (room->state == DR_ROOM_PLAYING || room->state == DR_ROOM_FINISHED) {
        return -EINVAL;
    }
    room->players[index].ready = ready;
    room->version++;
    room->updated_ms = now_ms;
    if (out_result != NULL) {
        out_result->changed = true;
    }
    (void)dr_room_maybe_start(room, now_ms, out_result);
    return 0;
}

int dr_room_set_input(dr_room_t *room, const char *session_token, double move_x, double move_y,
                      double aim, bool fire, bool dash)
{
    dr_player_t *player;
    double len;
    int index;

    index = dr_room_player_for_token(room, session_token);
    if (index < 0) {
        return -EACCES;
    }
    player = &room->players[index];
    len = sqrt(move_x * move_x + move_y * move_y);
    if (len > 1.0) {
        move_x /= len;
        move_y /= len;
    }
    player->input.move_x = dr_clamp(move_x, -1.0, 1.0);
    player->input.move_y = dr_clamp(move_y, -1.0, 1.0);
    player->input.aim = aim;
    player->input.fire = fire;
    player->input.dash = dash;
    return 0;
}

int dr_room_set_name(dr_room_t *room, const char *session_token, const char *name)
{
    int index;
    size_t i;

    if (room == NULL || session_token == NULL || name == NULL || name[0] == '\0') {
        return -EINVAL;
    }
    index = dr_room_player_for_token(room, session_token);
    if (index >= 0) {
        dr_copy(room->players[index].participant.name, sizeof(room->players[index].participant.name), name);
        room->version++;
        return 0;
    }
    for (i = 0u; i < room->spectator_count; i++) {
        if (strcmp(room->spectators[i].token, session_token) == 0) {
            dr_copy(room->spectators[i].name, sizeof(room->spectators[i].name), name);
            room->version++;
            return 0;
        }
    }
    return -EACCES;
}

static void dr_projectile_spawn(dr_room_t *room, int owner)
{
    dr_player_t *player = &room->players[owner];
    size_t i;

    for (i = 0u; i < DR_MAX_PROJECTILES; i++) {
        if (!room->projectiles[i].active) {
            dr_projectile_t *p = &room->projectiles[i];
            double c = cos(player->aim);
            double s = sin(player->aim);

            p->active = true;
            p->owner = owner;
            p->x = player->x + c * (DR_PLAYER_RADIUS + 7.0);
            p->y = player->y + s * (DR_PLAYER_RADIUS + 7.0);
            p->vx = c * DR_PROJECTILE_SPEED;
            p->vy = s * DR_PROJECTILE_SPEED;
            p->ttl_ms = DR_PROJECTILE_TTL_MS;
            p->damage = DR_PROJECTILE_DAMAGE;
            player->fire_cooldown_ms = player->rapid_ms > 0 ? DR_RAPID_FIRE_COOLDOWN_MS : DR_FIRE_COOLDOWN_MS;
            return;
        }
    }
}

static void dr_player_score_kill(dr_room_t *room, int killer, int victim)
{
    if (killer >= 0 && killer < DR_MAX_PLAYERS && killer != victim &&
        dr_player_active(&room->players[killer])) {
        room->players[killer].kills++;
        room->players[killer].score++;
    }
}

static void dr_player_damage(dr_room_t *room, int victim, int attacker, int damage)
{
    dr_player_t *player = &room->players[victim];

    if (!dr_player_active(player) || !player->alive || player->invuln_ms > 0) {
        return;
    }
    player->hp -= damage;
    player->last_hit_by = attacker;
    if (player->hp <= 0) {
        player->hp = 0;
        player->alive = false;
        dr_player_score_kill(room, attacker, victim);
    }
}

static void dr_apply_knockback(dr_room_t *room, int victim, int attacker, double force)
{
    dr_player_t *target = &room->players[victim];
    dr_player_t *source = &room->players[attacker];
    double dx = target->x - source->x;
    double dy = target->y - source->y;
    double len = sqrt(dx * dx + dy * dy);

    if (len < 0.001) {
        dx = cos(source->aim);
        dy = sin(source->aim);
        len = 1.0;
    }
    target->x += dx / len * force;
    target->y += dy / len * force;
    if (target->x < -DR_PLAYER_RADIUS || target->x > (double)DR_FIELD_W + DR_PLAYER_RADIUS ||
        target->y < -DR_PLAYER_RADIUS || target->y > (double)DR_FIELD_H + DR_PLAYER_RADIUS) {
        target->hp = 0;
        target->alive = false;
        target->last_hit_by = attacker;
        dr_player_score_kill(room, attacker, victim);
    } else {
        target->x = dr_clamp(target->x, DR_PLAYER_RADIUS, (double)DR_FIELD_W - DR_PLAYER_RADIUS);
        target->y = dr_clamp(target->y, DR_PLAYER_RADIUS, (double)DR_FIELD_H - DR_PLAYER_RADIUS);
    }
}

static void dr_apply_pickup(dr_player_t *player, dr_pickup_type_t type)
{
    if (type == DR_PICKUP_HEALTH) {
        player->hp += 35;
        if (player->hp > DR_MAX_HP) {
            player->hp = DR_MAX_HP;
        }
    } else if (type == DR_PICKUP_ENERGY) {
        player->energy += 55.0;
        if (player->energy > DR_MAX_ENERGY) {
            player->energy = DR_MAX_ENERGY;
        }
    } else if (type == DR_PICKUP_RAPID) {
        player->rapid_ms = DR_RAPID_DURATION_MS;
    }
}

static void dr_update_player(dr_room_t *room, int index, double dt, uint32_t dt_ms)
{
    dr_player_t *player = &room->players[index];
    double mx;
    double my;
    double len;

    if (!dr_player_active(player) || !player->alive) {
        return;
    }
    player->fire_cooldown_ms = dr_sub_ms(player->fire_cooldown_ms, dt_ms);
    player->dash_cooldown_ms = dr_sub_ms(player->dash_cooldown_ms, dt_ms);
    player->invuln_ms = dr_sub_ms(player->invuln_ms, dt_ms);
    player->dash_ms = dr_sub_ms(player->dash_ms, dt_ms);
    player->rapid_ms = dr_sub_ms(player->rapid_ms, dt_ms);
    player->energy += DR_ENERGY_REGEN_PER_SEC * dt;
    if (player->energy > DR_MAX_ENERGY) {
        player->energy = DR_MAX_ENERGY;
    }
    player->aim = player->input.aim;
    mx = player->input.move_x;
    my = player->input.move_y;
    len = sqrt(mx * mx + my * my);
    if (len > 1.0) {
        mx /= len;
        my /= len;
    }
    player->x += mx * DR_PLAYER_SPEED * dt;
    player->y += my * DR_PLAYER_SPEED * dt;
    if (player->input.dash && player->dash_cooldown_ms == 0 && player->energy >= DR_DASH_COST) {
        double dx = len > 0.05 ? mx : cos(player->aim);
        double dy = len > 0.05 ? my : sin(player->aim);
        double dlen = sqrt(dx * dx + dy * dy);

        player->energy -= DR_DASH_COST;
        player->dash_cooldown_ms = DR_DASH_COOLDOWN_MS;
        player->dash_ms = DR_DASH_ACTIVE_MS;
        player->invuln_ms = DR_DASH_INVULN_MS;
        player->dash_hits = 0u;
        player->x += dx / dlen * DR_DASH_DISTANCE;
        player->y += dy / dlen * DR_DASH_DISTANCE;
        player->input.dash = false;
    }
    player->x = dr_clamp(player->x, DR_PLAYER_RADIUS, (double)DR_FIELD_W - DR_PLAYER_RADIUS);
    player->y = dr_clamp(player->y, DR_PLAYER_RADIUS, (double)DR_FIELD_H - DR_PLAYER_RADIUS);
    if (player->input.fire && player->fire_cooldown_ms == 0) {
        dr_projectile_spawn(room, index);
    }
}

static void dr_update_projectiles(dr_room_t *room, double dt, uint32_t dt_ms)
{
    size_t i;

    for (i = 0u; i < DR_MAX_PROJECTILES; i++) {
        dr_projectile_t *p = &room->projectiles[i];
        size_t j;

        if (!p->active) {
            continue;
        }
        p->ttl_ms = dr_sub_ms(p->ttl_ms, dt_ms);
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        if (p->ttl_ms == 0 || p->x < 0.0 || p->x > (double)DR_FIELD_W ||
            p->y < 0.0 || p->y > (double)DR_FIELD_H) {
            p->active = false;
            continue;
        }
        for (j = 0u; j < DR_MAX_PLAYERS; j++) {
            dr_player_t *target = &room->players[j];
            double hit_radius = DR_PLAYER_RADIUS + DR_PROJECTILE_RADIUS;

            if ((int)j == p->owner || !dr_player_active(target) || !target->alive) {
                continue;
            }
            if (dr_dist2(p->x, p->y, target->x, target->y) <= hit_radius * hit_radius) {
                dr_player_damage(room, (int)j, p->owner, p->damage);
                p->active = false;
                break;
            }
        }
    }
}

static void dr_update_dash_hits(dr_room_t *room)
{
    size_t i;
    size_t j;

    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        dr_player_t *attacker = &room->players[i];
        if (!dr_player_active(attacker) || !attacker->alive || attacker->dash_ms == 0) {
            continue;
        }
        for (j = 0u; j < DR_MAX_PLAYERS; j++) {
            dr_player_t *target = &room->players[j];
            double hit_radius = DR_PLAYER_RADIUS * 2.0;
            uint32_t bit = 1u << j;

            if (i == j || (attacker->dash_hits & bit) != 0u ||
                !dr_player_active(target) || !target->alive) {
                continue;
            }
            if (dr_dist2(attacker->x, attacker->y, target->x, target->y) <= hit_radius * hit_radius) {
                attacker->dash_hits |= bit;
                dr_player_damage(room, (int)j, (int)i, DR_DASH_DAMAGE);
                if (target->alive) {
                    dr_apply_knockback(room, (int)j, (int)i, DR_DASH_KNOCKBACK);
                }
            }
        }
    }
}

static void dr_update_pickups(dr_room_t *room, uint32_t dt_ms)
{
    size_t i;
    size_t j;

    room->pickup_spawn_ms = dr_sub_ms(room->pickup_spawn_ms, dt_ms);
    if (room->pickup_spawn_ms == 0) {
        dr_spawn_pickup(room);
        room->pickup_spawn_ms = dr_room_random_range(room, 1700u, 3300u);
    }
    for (i = 0u; i < DR_MAX_PICKUPS; i++) {
        dr_pickup_t *pickup = &room->pickups[i];
        double hit_radius = DR_PLAYER_RADIUS + DR_PICKUP_RADIUS;

        if (!pickup->active) {
            continue;
        }
        for (j = 0u; j < DR_MAX_PLAYERS; j++) {
            dr_player_t *player = &room->players[j];
            if (!dr_player_active(player) || !player->alive) {
                continue;
            }
            if (dr_dist2(player->x, player->y, pickup->x, pickup->y) <= hit_radius * hit_radius) {
                dr_apply_pickup(player, pickup->type);
                pickup->active = false;
                break;
            }
        }
    }
}

static int dr_best_goal_player(const dr_room_t *room)
{
    int best = -1;
    int best_score = -1;
    size_t i;

    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (dr_player_active(&room->players[i]) && room->players[i].score >= DR_GOAL_SCORE &&
            room->players[i].score > best_score) {
            best = (int)i;
            best_score = room->players[i].score;
        }
    }
    return best;
}

static void dr_room_finish_round(dr_room_t *room, int survivor, int64_t now_ms, dr_step_result_t *result)
{
    int game_winner;
    size_t i;

    room->round_winner = survivor;
    if (survivor >= 0) {
        room->players[survivor].score += 2;
    }
    game_winner = dr_best_goal_player(room);
    if (game_winner >= 0) {
        room->state = DR_ROOM_FINISHED;
        room->game_winner = game_winner;
        if (result != NULL) {
            result->game_finished = true;
            result->game_winner = game_winner;
        }
    } else {
        room->state = DR_ROOM_ROUND_OVER;
    }
    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (dr_player_active(&room->players[i])) {
            room->players[i].ready = false;
            memset(&room->players[i].input, 0, sizeof(room->players[i].input));
        }
    }
    dr_clear_entities(room);
    room->version++;
    room->updated_ms = now_ms;
    if (result != NULL) {
        result->changed = true;
        result->round_ended = true;
        result->round_winner = survivor;
    }
}

int dr_room_step(dr_room_t *room, int64_t now_ms, uint32_t dt_ms, dr_step_result_t *out_result)
{
    double dt;
    int alive_count = 0;
    int survivor = -1;
    size_t i;

    dr_step_result_clear(out_result);
    if (room == NULL) {
        return -EINVAL;
    }
    if (room->state != DR_ROOM_PLAYING) {
        return 0;
    }
    dt = (double)dt_ms / 1000.0;
    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        dr_update_player(room, (int)i, dt, dt_ms);
    }
    dr_update_projectiles(room, dt, dt_ms);
    dr_update_dash_hits(room);
    dr_update_pickups(room, dt_ms);

    for (i = 0u; i < DR_MAX_PLAYERS; i++) {
        if (dr_player_active(&room->players[i]) && room->players[i].alive) {
            alive_count++;
            survivor = (int)i;
        }
    }
    if (alive_count <= 1) {
        dr_room_finish_round(room, survivor, now_ms, out_result);
    }
    return 0;
}

static int dr_append_player_json(const dr_room_t *room, int index, lt_buf_t *out)
{
    const dr_player_t *player = &room->players[index];
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", dr_player_id(index), false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", player->participant.name, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "ready", player->ready, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "alive", player->alive, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "score", player->score, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "kills", player->kills, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "hp", player->hp, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"energy\":%.1f,\"x\":%.2f,\"y\":%.2f,\"aim\":%.5f",
                                       player->energy, player->x, player->y, player->aim);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"color\":\"#%06x\"", (unsigned)player->color);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int dr_append_projectiles_json(const dr_room_t *room, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc = lt_buf_append_cstr(out, ",\"projectiles\":[");

    for (i = 0u; rc == 0 && i < DR_MAX_PROJECTILES; i++) {
        const dr_projectile_t *p = &room->projectiles[i];
        if (!p->active) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"owner\":\"%s\",\"x\":%.2f,\"y\":%.2f}",
                                           dr_player_id(p->owner), p->x, p->y);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

static int dr_append_pickups_json(const dr_room_t *room, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc = lt_buf_append_cstr(out, ",\"pickups\":[");

    for (i = 0u; rc == 0 && i < DR_MAX_PICKUPS; i++) {
        const dr_pickup_t *pickup = &room->pickups[i];
        if (!pickup->active) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"type\":\"%s\",\"x\":%.2f,\"y\":%.2f}",
                                           dr_pickup_type_name(pickup->type), pickup->x, pickup->y);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

int dr_room_snapshot_json(const dr_room_t *room, const char *viewer_token, lt_buf_t *out)
{
    int viewer_index;
    dr_role_t viewer_role;
    size_t i;
    bool comma = false;
    int rc;

    if (room == NULL || out == NULL) {
        return -EINVAL;
    }
    viewer_role = dr_room_role_for_token(room, viewer_token);
    viewer_index = dr_room_player_for_token(room, viewer_token);
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", dr_room_state_name(room->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "version", (int64_t)room->version, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "viewer_role", dr_role_name(viewer_role), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "viewer_player_id", dr_player_id(viewer_index), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "field_w", DR_FIELD_W, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "field_h", DR_FIELD_H, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "goal_score", DR_GOAL_SCORE, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "round", room->round, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "round_winner", dr_player_id(room->round_winner), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "game_winner", dr_player_id(room->game_winner), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "server_time_ms", lt_time_wall_ms(), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "spectators", (int64_t)room->spectator_count, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"players\":[");
    for (i = 0u; rc == 0 && i < DR_MAX_PLAYERS; i++) {
        if (!dr_player_active(&room->players[i])) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : dr_append_player_json(room, (int)i, out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    rc = rc != 0 ? rc : dr_append_projectiles_json(room, out);
    rc = rc != 0 ? rc : dr_append_pickups_json(room, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int dr_manager_rooms_json(const dr_manager_t *manager, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"rooms\":[");
    for (i = 0u; rc == 0 && i < manager->room_count; i++) {
        const dr_room_t *room = &manager->rooms[i];
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", dr_room_state_name(room->state), true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "players", (int64_t)dr_active_player_count(room), true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "spectators", (int64_t)room->spectator_count, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}
