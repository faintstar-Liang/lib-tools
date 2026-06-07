#include "dr_core.h"

#include <tools/buf.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static int force_start(dr_room_t *room, char tokens[DR_MAX_PLAYERS][DR_TOKEN_LEN], size_t count)
{
    dr_step_result_t result;
    size_t i;

    for (i = 0u; i < count; i++) {
        CHECK(dr_room_set_ready(room, tokens[i], true, 1000, &result) == 0);
    }
    return 0;
}

int main(void)
{
    dr_manager_t manager;
    dr_room_t *room = NULL;
    dr_room_t *duel = NULL;
    char tokens[DR_MAX_PLAYERS][DR_TOKEN_LEN];
    char spectator[DR_TOKEN_LEN];
    dr_role_t role = DR_ROLE_NONE;
    int player_index = -1;
    dr_step_result_t result;
    lt_buf_t *json = NULL;
    size_t i;

    dr_manager_init(&manager);
    CHECK(dr_room_create(&manager, "Arena", &room) == 0);
    CHECK(room != NULL);
    CHECK(strlen(room->id) == 16u);
    CHECK(strlen(room->join_token) == 32u);
    CHECK(room->state == DR_ROOM_LOBBY);
    CHECK(dr_room_find(&manager, room->id) == room);
    CHECK(dr_room_token_valid(room, room->join_token));
    strcpy(tokens[0], room->players[0].participant.token);
    CHECK(dr_room_role_for_token(room, tokens[0]) == DR_ROLE_PLAYER);

    for (i = 1u; i < DR_MAX_PLAYERS; i++) {
        CHECK(dr_room_join(room, room->join_token, "P", tokens[i], &role, &player_index) == 0);
        CHECK(role == DR_ROLE_PLAYER);
        CHECK(player_index == (int)i);
    }
    CHECK(dr_room_join(room, room->join_token, "Watch", spectator, &role, &player_index) == 0);
    CHECK(role == DR_ROLE_SPECTATOR);
    CHECK(player_index == -1);
    CHECK(dr_room_set_name(room, spectator, "Observer") == 0);
    CHECK(dr_room_set_input(room, spectator, 1.0, 0.0, 0.0, false, false) == -EACCES);
    CHECK(dr_room_set_input(room, tokens[0], 3.0, 0.0, 0.0, false, false) == 0);
    CHECK(room->players[0].input.move_x == 1.0);

    CHECK(force_start(room, tokens, DR_MAX_PLAYERS) == 0);
    CHECK(room->state == DR_ROOM_PLAYING);
    CHECK(room->round == 1);
    CHECK(room->players[0].hp == 100);

    CHECK(dr_room_create(&manager, "Duel", &duel) == 0);
    strcpy(tokens[0], duel->players[0].participant.token);
    CHECK(dr_room_join(duel, duel->join_token, "P2", tokens[1], &role, &player_index) == 0);
    CHECK(force_start(duel, tokens, 2u) == 0);
    duel->players[0].x = 100.0;
    duel->players[0].y = 100.0;
    duel->players[0].aim = 0.0;
    duel->players[0].invuln_ms = 0;
    duel->players[1].x = 150.0;
    duel->players[1].y = 100.0;
    duel->players[1].invuln_ms = 0;
    CHECK(dr_room_set_input(duel, tokens[0], 0.0, 0.0, 0.0, true, false) == 0);
    CHECK(dr_room_step(duel, 2000, 33u, &result) == 0);
    CHECK(duel->players[1].hp == 65);
    CHECK(duel->players[0].fire_cooldown_ms > 0);

    duel->players[0].fire_cooldown_ms = 0;
    duel->players[1].hp = 20;
    duel->players[1].alive = true;
    CHECK(dr_room_set_input(duel, tokens[0], 0.0, 0.0, 0.0, true, false) == 0);
    CHECK(dr_room_step(duel, 2033, 33u, &result) == 0);
    CHECK(!duel->players[1].alive);
    CHECK(duel->players[0].kills == 1);
    CHECK(duel->players[0].score >= 1);
    CHECK(duel->state == DR_ROOM_ROUND_OVER);
    CHECK(result.round_ended);

    CHECK(force_start(duel, tokens, 2u) == 0);
    duel->players[0].x = 200.0;
    duel->players[0].y = 200.0;
    duel->players[0].aim = 0.0;
    duel->players[0].energy = 100.0;
    duel->players[0].dash_cooldown_ms = 0;
    duel->players[0].invuln_ms = 0;
    duel->players[1].x = 295.0;
    duel->players[1].y = 200.0;
    duel->players[1].hp = 100;
    duel->players[1].invuln_ms = 0;
    CHECK(dr_room_set_input(duel, tokens[0], 1.0, 0.0, 0.0, false, true) == 0);
    CHECK(dr_room_step(duel, 3000, 33u, &result) == 0);
    CHECK(duel->players[0].energy < 100.0);
    CHECK(duel->players[0].dash_cooldown_ms > 0);
    CHECK(duel->players[1].hp < 100);

    duel->pickups[0].active = true;
    duel->pickups[0].type = DR_PICKUP_HEALTH;
    duel->pickups[0].x = duel->players[0].x;
    duel->pickups[0].y = duel->players[0].y;
    duel->players[0].hp = 50;
    CHECK(dr_room_step(duel, 3033, 33u, &result) == 0);
    CHECK(duel->players[0].hp == 85);
    CHECK(!duel->pickups[0].active);

    duel->players[0].score = DR_GOAL_SCORE - 2;
    duel->players[1].alive = false;
    CHECK(dr_room_step(duel, 3066, 33u, &result) == 0);
    CHECK(duel->state == DR_ROOM_FINISHED);
    CHECK(result.game_finished);
    CHECK(result.game_winner == 0);

    CHECK(lt_buf_new(16384u, &json) == 0);
    CHECK(dr_room_snapshot_json(duel, tokens[0], json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"projectiles\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"pickups\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"viewer_role\":\"player\"") != NULL);
    lt_buf_clear(json);
    CHECK(dr_manager_rooms_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "Duel") != NULL);
    lt_buf_free(json);
    return 0;
}
