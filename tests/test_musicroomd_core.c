#include "mr_core.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

static int write_file(const char *path, const char *content)
{
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    size_t len = strlen(content);

    if (fd < 0) {
        return -1;
    }
    if (write(fd, content, len) != (ssize_t)len) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

int main(void)
{
    char dir[] = "/tmp/musicroomd-core-XXXXXX";
    char song_path[256];
    char playlist_path[256];
    char source_id[32];
    mr_library_t library;
    mr_room_manager_t rooms;
    mr_room_t *room = NULL;
    char session[MR_TOKEN_LEN];
    bool owner = false;
    lt_buf_t *json = NULL;

    CHECK(mkdtemp(dir) != NULL);
    (void)snprintf(song_path, sizeof(song_path), "%s/song.mp3", dir);
    (void)snprintf(playlist_path, sizeof(playlist_path), "%s/list.m3u", dir);
    CHECK(write_file(song_path, "fake-audio") == 0);
    CHECK(write_file(playlist_path, "#EXTM3U\n#EXTINF:10,Remote Song\nhttps://example.com/song.mp3\n") == 0);

    mr_library_init(&library);
    CHECK(mr_library_add_source(&library, "local", "Local", dir, source_id) == 0);
    CHECK(mr_library_scan_local(&library, source_id) == 0);
    CHECK(library.track_count == 1u);
    CHECK(strcmp(library.tracks[0].title, "song") == 0);

    CHECK(mr_library_add_source(&library, "m3u", "M3U", playlist_path, source_id) == 0);
    CHECK(mr_library_load_m3u(&library, source_id, playlist_path) == 1);
    CHECK(library.track_count == 2u);
    CHECK(mr_url_is_safe_public_http("https://example.com/a.mp3"));
    CHECK(!mr_url_is_safe_public_http("file:///tmp/a.mp3"));
    CHECK(!mr_url_is_safe_public_http("http://127.0.0.1/a.mp3"));

    CHECK(lt_buf_new(1024u, &json) == 0);
    CHECK(mr_library_search_json(&library, "song", NULL, 10u, json) == 0);
    CHECK(strstr(lt_buf_data(json), "tracks") != NULL);
    lt_buf_clear(json);

    mr_room_manager_init(&rooms);
    CHECK(mr_room_create(&rooms, "Room", &room) == 0);
    CHECK(mr_room_join(room, room->owner_token, "Owner", session, &owner) == 0);
    CHECK(owner);
    CHECK(mr_room_enqueue(room, &library, library.tracks[0].id, session) == 0);
    CHECK(mr_room_play(room, room->owner_token, 1000) == 0);
    CHECK(mr_room_pause(room, room->owner_token, 2000) == 0);
    CHECK(room->position_ms == 1000);
    CHECK(mr_room_seek(room, room->owner_token, 5000, 3000) == 0);
    CHECK(mr_room_snapshot_json(room, &library, json) == 0);
    CHECK(strstr(lt_buf_data(json), "queue") != NULL);

    lt_buf_free(json);
    unlink(song_path);
    unlink(playlist_path);
    rmdir(dir);
    return 0;
}
