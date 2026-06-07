#include "tr_core.h"

#include <tools/buf.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static int force_start(tr_room_t *room, char tokens[TR_MAX_PLAYERS][TR_TOKEN_LEN], size_t count)
{
    tr_step_result_t result;
    size_t i;

    for (i = 0u; i < count; i++) {
        CHECK(tr_room_set_ready(room, tokens[i], true, 1000, &result) == 0);
    }
    return 0;
}

static int step_many(tr_room_t *room, int steps)
{
    tr_step_result_t result;
    int i;

    for (i = 0; i < steps; i++) {
        CHECK(tr_room_step(room, 1000 + i * 33, 33u, &result) == 0);
        if (room->state != TR_ROOM_PLAYING) {
            break;
        }
    }
    return 0;
}

int main(void)
{
    tr_manager_t manager;
    tr_room_t *room = NULL;
    tr_room_t *duel = NULL;
    char tokens[TR_MAX_PLAYERS][TR_TOKEN_LEN];
    char spectator[TR_TOKEN_LEN];
    tr_role_t role = TR_ROLE_NONE;
    int player_index = -1;
    tr_step_result_t result;
    lt_buf_t *json = NULL;
    size_t i;

    tr_manager_init(&manager);
    CHECK(tr_room_create(&manager, "Arena", &room) == 0);
    CHECK(room != NULL);
    CHECK(strlen(room->id) == 16u);
    CHECK(strlen(room->join_token) == 32u);
    CHECK(room->state == TR_ROOM_LOBBY);
    CHECK(tr_room_find(&manager, room->id) == room);
    CHECK(tr_room_token_valid(room, room->join_token));
    strcpy(tokens[0], room->players[0].participant.token);
    CHECK(tr_room_role_for_token(room, tokens[0]) == TR_ROLE_PLAYER);

    for (i = 1u; i < TR_MAX_PLAYERS; i++) {
        CHECK(tr_room_join(room, room->join_token, "P", tokens[i], &role, &player_index) == 0);
        CHECK(role == TR_ROLE_PLAYER);
        CHECK(player_index == (int)i);
    }
    CHECK(tr_room_join(room, room->join_token, "Watch", spectator, &role, &player_index) == 0);
    CHECK(role == TR_ROLE_SPECTATOR);
    CHECK(player_index == -1);
    CHECK(tr_room_set_name(room, spectator, "Observer") == 0);
    CHECK(tr_room_set_input(room, spectator, 1) == -EACCES);
    CHECK(tr_room_set_input(room, tokens[0], 2) == -EINVAL);
    CHECK(tr_room_set_input(room, tokens[0], -1) == 0);

    CHECK(force_start(room, tokens, TR_MAX_PLAYERS) == 0);
    CHECK(room->state == TR_ROOM_PLAYING);
    CHECK(room->round == 1);
    CHECK(room->players[0].alive);
    CHECK(step_many(room, 2) == 0);
    CHECK(room->players[0].x != 0.0);

    CHECK(tr_room_create(&manager, "Duel", &duel) == 0);
    strcpy(tokens[0], duel->players[0].participant.token);
    CHECK(tr_room_join(duel, duel->join_token, "P2", tokens[1], &role, &player_index) == 0);
    CHECK(force_start(duel, tokens, 2u) == 0);
    CHECK(duel->state == TR_ROOM_PLAYING);
    duel->players[0].x = 2.0;
    duel->players[0].y = 100.0;
    duel->players[0].angle = 3.14159265358979323846;
    duel->players[0].turn = 0;
    duel->players[1].x = 400.0;
    duel->players[1].y = 260.0;
    duel->players[1].angle = 0.0;
    duel->players[1].turn = 0;
    CHECK(tr_room_step(duel, 2000, 33u, &result) == 0);
    CHECK(duel->state == TR_ROOM_ROUND_OVER);
    CHECK(result.round_ended);
    CHECK(result.round_winner == 1);
    CHECK(duel->players[1].score == 1);

    duel->players[1].score = TR_GOAL_SCORE - 1;
    CHECK(force_start(duel, tokens, 2u) == 0);
    duel->players[0].x = 2.0;
    duel->players[0].y = 100.0;
    duel->players[0].angle = 3.14159265358979323846;
    duel->players[1].x = 400.0;
    duel->players[1].y = 260.0;
    duel->players[1].angle = 0.0;
    CHECK(tr_room_step(duel, 3000, 33u, &result) == 0);
    CHECK(duel->state == TR_ROOM_FINISHED);
    CHECK(result.game_finished);
    CHECK(result.game_winner == 1);

    CHECK(lt_buf_new(16384u, &json) == 0);
    CHECK(tr_room_snapshot_json(duel, tokens[1], json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"grid_b64\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"viewer_role\":\"player\"") != NULL);
    lt_buf_clear(json);
    CHECK(tr_manager_rooms_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "Duel") != NULL);
    lt_buf_free(json);
    return 0;
}
