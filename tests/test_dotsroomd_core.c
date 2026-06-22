#include "dg_core.h"

#include <tools/buf.h>

#include <errno.h>
#include <string.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static int claim(dg_room_t *room, const char *token, const char *dir,
                 int row, int col, uint64_t version)
{
    dg_edge_dir_t parsed;
    dg_move_result_t result;

    CHECK(dg_parse_edge_dir(dir, &parsed) == 0);
    return dg_room_claim_edge(room, token, parsed, row, col, version, &result);
}

int main(void)
{
    dg_manager_t manager;
    dg_room_t *room = NULL;
    dg_room_t *single = NULL;
    dg_room_t *dbl = NULL;
    dg_room_t *finish = NULL;
    char p1[DG_TOKEN_LEN];
    char p2[DG_TOKEN_LEN];
    char spectator[DG_TOKEN_LEN];
    dg_role_t role = DG_ROLE_NONE;
    dg_move_result_t result;
    lt_buf_t *json = NULL;

    dg_manager_init(&manager);
    CHECK(dg_room_create(&manager, "bad", 1, 4, &room) == -EINVAL);
    CHECK(dg_room_create(&manager, "Room", 4, 4, &room) == 0);
    CHECK(room != NULL);
    CHECK(strlen(room->id) == 16u);
    CHECK(strlen(room->join_token) == 32u);
    CHECK(room->state == DG_ROOM_WAITING);
    CHECK(dg_room_find(&manager, room->id) == room);
    CHECK(dg_room_token_valid(room, room->join_token));
    strcpy(p1, room->players[0].token);
    CHECK(dg_room_role_for_token(room, p1) == DG_ROLE_P1);
    CHECK(dg_room_join(room, "bad", "P2", p2, &role) == -EACCES);
    CHECK(dg_room_join(room, room->join_token, "P2", p2, &role) == 0);
    CHECK(role == DG_ROLE_P2);
    CHECK(room->state == DG_ROOM_PLAYING);
    CHECK(dg_room_join(room, room->join_token, "Watch", spectator, &role) == 0);
    CHECK(role == DG_ROLE_SPECTATOR);
    CHECK(dg_room_role_for_token(room, spectator) == DG_ROLE_SPECTATOR);

    CHECK(claim(room, p2, "h", 0, 0, room->version) == -1);
    CHECK(claim(room, p1, "h", -1, 0, room->version) == -ERANGE);
    CHECK(claim(room, spectator, "h", 0, 0, room->version) == -EACCES);
    CHECK(claim(room, p1, "h", 0, 0, room->version + 1u) == -ESTALE);
    CHECK(claim(room, p1, "h", 0, 0, room->version) == 0);
    CHECK(room->turn == DG_ROLE_P2);
    CHECK(claim(room, p2, "h", 0, 0, room->version) == -EEXIST);

    CHECK(dg_room_create(&manager, "Single", 2, 2, &single) == 0);
    strcpy(p1, single->players[0].token);
    CHECK(dg_room_join(single, single->join_token, "P2", p2, &role) == 0);
    single->h_edges[0][0] = true;
    single->v_edges[0][0] = true;
    single->v_edges[0][1] = true;
    single->turn = DG_ROLE_P1;
    CHECK(dg_room_claim_edge(single, p1, DG_EDGE_H, 1, 0, single->version, &result) == 0);
    CHECK(result.boxes_claimed == 1);
    CHECK(single->score[0] == 1);
    CHECK(single->turn == DG_ROLE_P1);
    CHECK(single->state == DG_ROOM_PLAYING);

    CHECK(dg_room_create(&manager, "Double", 2, 2, &dbl) == 0);
    strcpy(p1, dbl->players[0].token);
    CHECK(dg_room_join(dbl, dbl->join_token, "P2", p2, &role) == 0);
    dbl->h_edges[0][0] = true;
    dbl->h_edges[1][0] = true;
    dbl->v_edges[0][0] = true;
    dbl->h_edges[0][1] = true;
    dbl->h_edges[1][1] = true;
    dbl->v_edges[0][2] = true;
    dbl->turn = DG_ROLE_P1;
    CHECK(dg_room_claim_edge(dbl, p1, DG_EDGE_V, 0, 1, dbl->version, &result) == 0);
    CHECK(result.boxes_claimed == 2);
    CHECK(dbl->score[0] == 2);
    CHECK(dbl->turn == DG_ROLE_P1);
    CHECK(dbl->claimed_boxes == 2);

    CHECK(dg_room_create(&manager, "Finish", 2, 2, &finish) == 0);
    strcpy(p1, finish->players[0].token);
    CHECK(dg_room_join(finish, finish->join_token, "P2", p2, &role) == 0);
    finish->boxes[0][0] = (unsigned char)DG_ROLE_P1;
    finish->boxes[0][1] = (unsigned char)DG_ROLE_P1;
    finish->boxes[1][0] = (unsigned char)DG_ROLE_P2;
    finish->score[0] = 2;
    finish->score[1] = 1;
    finish->claimed_boxes = 3;
    finish->h_edges[1][1] = true;
    finish->h_edges[2][1] = true;
    finish->v_edges[1][1] = true;
    finish->turn = DG_ROLE_P1;
    CHECK(dg_parse_edge_dir("v", &(dg_edge_dir_t){0}) == 0);
    CHECK(dg_room_claim_edge(finish, p1, DG_EDGE_V, 1, 2, finish->version, &result) == 0);
    CHECK(result.boxes_claimed == 1);
    CHECK(finish->state == DG_ROOM_FINISHED);
    CHECK(finish->winner == DG_ROLE_P1);

    CHECK(lt_buf_new(4096u, &json) == 0);
    CHECK(dg_room_snapshot_json(finish, p1, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"edges\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"boxes\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"viewer_role\":\"p1\"") != NULL);
    lt_buf_clear(json);
    CHECK(dg_manager_rooms_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "Finish") != NULL);
    lt_buf_free(json);
    return 0;
}
