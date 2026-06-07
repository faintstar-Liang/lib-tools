#include "mr_core.h"

#include <tools/http.h>
#include <tools/json.h>
#include <tools/path.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static unsigned long g_token_counter = 1u;

static void mr_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

static const char *mr_basename(const char *path)
{
    const char *slash;

    if (path == NULL) {
        return "";
    }
    slash = strrchr(path, '/');
    return slash == NULL ? path : slash + 1;
}

static void mr_title_from_path(const char *path, char *out, size_t out_size)
{
    const char *base = mr_basename(path);
    const char *dot = strrchr(base, '.');
    size_t len = dot == NULL ? strlen(base) : (size_t)(dot - base);

    if (len >= out_size) {
        len = out_size - 1u;
    }
    memcpy(out, base, len);
    out[len] = '\0';
}

static bool mr_str_contains_case(const char *haystack, const char *needle)
{
    size_t needle_len;
    const char *p;

    if (needle == NULL || needle[0] == '\0') {
        return true;
    }
    if (haystack == NULL) {
        return false;
    }
    needle_len = strlen(needle);
    for (p = haystack; *p != '\0'; p++) {
        if (strncasecmp(p, needle, needle_len) == 0) {
            return true;
        }
    }
    return false;
}

int64_t mr_now_ms(void)
{
    struct timeval tv;

    if (gettimeofday(&tv, NULL) != 0) {
        return 0;
    }
    return (int64_t)tv.tv_sec * 1000 + (int64_t)(tv.tv_usec / 1000);
}

void mr_make_token(char out[MR_TOKEN_LEN])
{
    unsigned char bytes[16];
    ssize_t read_len;
    int fd;
    size_t i;
    static const char hex[] = "0123456789abcdef";

    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        read_len = read(fd, bytes, sizeof(bytes));
        close(fd);
    } else {
        read_len = -1;
    }

    if (read_len != (ssize_t)sizeof(bytes)) {
        uint64_t seed = (uint64_t)mr_now_ms() ^ ((uint64_t)getpid() << 16u) ^ g_token_counter++;
        for (i = 0u; i < sizeof(bytes); i++) {
            seed = seed * 6364136223846793005ULL + 1ULL;
            bytes[i] = (unsigned char)(seed >> 32u);
        }
    }

    for (i = 0u; i < sizeof(bytes); i++) {
        out[i * 2u] = hex[(bytes[i] >> 4u) & 0x0fu];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
    out[MR_TOKEN_LEN - 1u] = '\0';
}

void mr_library_init(mr_library_t *library)
{
    if (library != NULL) {
        memset(library, 0, sizeof(*library));
    }
}

void mr_room_manager_init(mr_room_manager_t *rooms)
{
    if (rooms != NULL) {
        memset(rooms, 0, sizeof(*rooms));
    }
}

int mr_library_add_source(mr_library_t *library, const char *type, const char *name, const char *root, char out_id[32])
{
    mr_source_t *source;

    if (library == NULL || type == NULL || name == NULL || root == NULL) {
        return -EINVAL;
    }
    if (library->source_count >= MR_MAX_SOURCES) {
        return -ENOSPC;
    }
    source = &library->sources[library->source_count];
    (void)snprintf(source->id, sizeof(source->id), "src%03u", (unsigned)library->source_count + 1u);
    mr_copy(source->type, sizeof(source->type), type);
    mr_copy(source->name, sizeof(source->name), name);
    mr_copy(source->root, sizeof(source->root), root);
    source->enabled = true;
    library->source_count++;
    if (out_id != NULL) {
        mr_copy(out_id, 32u, source->id);
    }
    return 0;
}

static mr_source_t *mr_library_find_source(mr_library_t *library, const char *source_id)
{
    size_t i;

    if (library == NULL || source_id == NULL) {
        return NULL;
    }
    for (i = 0u; i < library->source_count; i++) {
        if (strcmp(library->sources[i].id, source_id) == 0) {
            return &library->sources[i];
        }
    }
    return NULL;
}

static int mr_library_add_track(mr_library_t *library, const mr_track_t *track)
{
    mr_track_t *dst;

    if (library == NULL || track == NULL) {
        return -EINVAL;
    }
    if (library->track_count >= MR_MAX_TRACKS) {
        return -ENOSPC;
    }
    dst = &library->tracks[library->track_count];
    *dst = *track;
    (void)snprintf(dst->id, sizeof(dst->id), "trk%06u", (unsigned)library->track_count + 1u);
    library->track_count++;
    return 0;
}

static int mr_scan_local_dir(mr_library_t *library, const mr_source_t *source, const char *dir, unsigned depth)
{
    DIR *handle;
    struct dirent *entry;

    if (depth > 12u) {
        return 0;
    }
    handle = opendir(dir);
    if (handle == NULL) {
        return -errno;
    }
    while ((entry = readdir(handle)) != NULL) {
        char path[1400];
        struct stat st;

        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        if (snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name) >= (int)sizeof(path)) {
            continue;
        }
        if (stat(path, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            (void)mr_scan_local_dir(library, source, path, depth + 1u);
        } else if (S_ISREG(st.st_mode) && lt_path_has_audio_extension(path)) {
            mr_track_t track;
            memset(&track, 0, sizeof(track));
            track.kind = MR_TRACK_LOCAL;
            track.playable = true;
            mr_copy(track.source_id, sizeof(track.source_id), source->id);
            mr_title_from_path(path, track.title, sizeof(track.title));
            mr_copy(track.uri, sizeof(track.uri), path);
            mr_copy(track.mime, sizeof(track.mime), lt_path_mime_type(path));
            (void)mr_library_add_track(library, &track);
        }
    }
    closedir(handle);
    return 0;
}

int mr_library_scan_local(mr_library_t *library, const char *source_id)
{
    mr_source_t *source = mr_library_find_source(library, source_id);

    if (source == NULL || strcmp(source->type, "local") != 0) {
        return -EINVAL;
    }
    return mr_scan_local_dir(library, source, source->root, 0u);
}

bool mr_url_is_safe_public_http(const char *url)
{
    const char *host_start;
    const char *host_end;
    char host[256];
    size_t len;

    if (url == NULL) {
        return false;
    }
    if (strncasecmp(url, "http://", 7u) == 0) {
        host_start = url + 7u;
    } else if (strncasecmp(url, "https://", 8u) == 0) {
        host_start = url + 8u;
    } else {
        return false;
    }
    host_end = host_start;
    while (*host_end != '\0' && *host_end != '/' && *host_end != ':' && *host_end != '?' && *host_end != '#') {
        host_end++;
    }
    len = (size_t)(host_end - host_start);
    if (len == 0u || len >= sizeof(host)) {
        return false;
    }
    memcpy(host, host_start, len);
    host[len] = '\0';
    if (strcasecmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 || strcmp(host, "::1") == 0) {
        return false;
    }
    if (strncmp(host, "10.", 3u) == 0 || strncmp(host, "192.168.", 8u) == 0 ||
        strncmp(host, "172.16.", 7u) == 0 || strncmp(host, "172.17.", 7u) == 0 ||
        strncmp(host, "172.18.", 7u) == 0 || strncmp(host, "172.19.", 7u) == 0 ||
        strncmp(host, "172.2", 5u) == 0 || strncmp(host, "172.30.", 7u) == 0 ||
        strncmp(host, "172.31.", 7u) == 0 || strncmp(host, "169.254.", 8u) == 0) {
        return false;
    }
    return true;
}

int mr_library_add_url_track(mr_library_t *library, const char *source_id, const char *title, const char *url)
{
    mr_source_t *source = mr_library_find_source(library, source_id);
    mr_track_t track;

    if (source == NULL || url == NULL || !mr_url_is_safe_public_http(url)) {
        return -EINVAL;
    }
    memset(&track, 0, sizeof(track));
    track.kind = MR_TRACK_URL;
    track.playable = true;
    mr_copy(track.source_id, sizeof(track.source_id), source->id);
    mr_copy(track.title, sizeof(track.title), title != NULL && title[0] != '\0' ? title : url);
    mr_copy(track.uri, sizeof(track.uri), url);
    mr_copy(track.mime, sizeof(track.mime), "audio/mpeg");
    return mr_library_add_track(library, &track);
}

int mr_library_load_m3u(mr_library_t *library, const char *source_id, const char *path)
{
    FILE *file;
    char line[2048];
    char pending_title[256] = "";
    int added = 0;

    if (library == NULL || source_id == NULL || path == NULL) {
        return -EINVAL;
    }
    file = fopen(path, "r");
    if (file == NULL) {
        return -errno;
    }
    while (fgets(line, sizeof(line), file) != NULL) {
        char *text = line;
        char *end;

        while (*text != '\0' && isspace((unsigned char)*text)) {
            text++;
        }
        end = text + strlen(text);
        while (end > text && isspace((unsigned char)end[-1])) {
            *--end = '\0';
        }
        if (*text == '\0') {
            continue;
        }
        if (strncmp(text, "#EXTINF:", 8u) == 0) {
            char *comma = strchr(text, ',');
            mr_copy(pending_title, sizeof(pending_title), comma != NULL ? comma + 1 : text + 8u);
            continue;
        }
        if (*text == '#') {
            continue;
        }
        if (mr_library_add_url_track(library, source_id, pending_title[0] != '\0' ? pending_title : text, text) == 0) {
            added++;
        }
        pending_title[0] = '\0';
    }
    fclose(file);
    return added;
}

const mr_track_t *mr_library_find_track(const mr_library_t *library, const char *track_id)
{
    size_t i;

    if (library == NULL || track_id == NULL) {
        return NULL;
    }
    for (i = 0u; i < library->track_count; i++) {
        if (strcmp(library->tracks[i].id, track_id) == 0) {
            return &library->tracks[i];
        }
    }
    return NULL;
}

static int mr_track_json(const mr_track_t *track, lt_buf_t *out)
{
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    if (rc != 0) {
        return rc;
    }
    rc = lt_json_append_key_string(out, "id", track->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "source_id", track->source_id, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "title", track->title, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "artist", track->artist, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "mime", track->mime, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "playable", track->playable, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int mr_library_search_json(const mr_library_t *library, const char *query, const char *source_id, size_t limit, lt_buf_t *out)
{
    size_t i;
    size_t emitted = 0u;
    int rc;

    if (library == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"tracks\":[");
    if (rc != 0) {
        return rc;
    }
    for (i = 0u; i < library->track_count && emitted < limit; i++) {
        const mr_track_t *track = &library->tracks[i];
        if (source_id != NULL && source_id[0] != '\0' && strcmp(track->source_id, source_id) != 0) {
            continue;
        }
        if (!mr_str_contains_case(track->title, query) && !mr_str_contains_case(track->artist, query)) {
            continue;
        }
        if (emitted > 0u) {
            rc = lt_buf_append_cstr(out, ",");
            if (rc != 0) {
                return rc;
            }
        }
        rc = mr_track_json(track, out);
        if (rc != 0) {
            return rc;
        }
        emitted++;
    }
    rc = lt_buf_append_cstr(out, "],");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "count", (int64_t)emitted, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int mr_sources_json(const mr_library_t *library, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (library == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"sources\":[");
    if (rc != 0) {
        return rc;
    }
    for (i = 0u; i < library->source_count; i++) {
        const mr_source_t *source = &library->sources[i];
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
            if (rc != 0) {
                return rc;
            }
        }
        rc = lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", source->id, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "type", source->type, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", source->name, true);
        rc = rc != 0 ? rc : lt_json_append_key_bool(out, "enabled", source->enabled, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
        if (rc != 0) {
            return rc;
        }
    }
    rc = lt_buf_append_cstr(out, "],");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "track_count", (int64_t)library->track_count, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int mr_room_create(mr_room_manager_t *rooms, const char *name, mr_room_t **out_room)
{
    mr_room_t *room;

    if (rooms == NULL || out_room == NULL) {
        return -EINVAL;
    }
    if (rooms->room_count >= MR_MAX_ROOMS) {
        return -ENOSPC;
    }
    room = &rooms->rooms[rooms->room_count];
    memset(room, 0, sizeof(*room));
    (void)snprintf(room->id, sizeof(room->id), "r%05u", (unsigned)rooms->room_count + 1u);
    mr_copy(room->name, sizeof(room->name), name != NULL && name[0] != '\0' ? name : "Music Room");
    mr_make_token(room->join_token);
    mr_make_token(room->owner_token);
    room->state = MR_PLAY_STOPPED;
    room->version = 1u;
    rooms->room_count++;
    *out_room = room;
    return 0;
}

mr_room_t *mr_room_find(mr_room_manager_t *rooms, const char *room_id)
{
    size_t i;

    if (rooms == NULL || room_id == NULL) {
        return NULL;
    }
    for (i = 0u; i < rooms->room_count; i++) {
        if (strcmp(rooms->rooms[i].id, room_id) == 0) {
            return &rooms->rooms[i];
        }
    }
    return NULL;
}

bool mr_room_token_is_owner(const mr_room_t *room, const char *token)
{
    return room != NULL && token != NULL && strcmp(room->owner_token, token) == 0;
}

bool mr_room_token_can_join(const mr_room_t *room, const char *token)
{
    return room != NULL && token != NULL &&
           (strcmp(room->join_token, token) == 0 || strcmp(room->owner_token, token) == 0);
}

int mr_room_join(mr_room_t *room, const char *token, const char *name, char out_session[MR_TOKEN_LEN], bool *out_owner)
{
    mr_member_t *member;
    bool owner;

    if (room == NULL || !mr_room_token_can_join(room, token) || out_session == NULL) {
        return -EACCES;
    }
    if (room->member_count >= MR_MAX_MEMBERS) {
        return -ENOSPC;
    }
    owner = mr_room_token_is_owner(room, token);
    member = &room->members[room->member_count++];
    memset(member, 0, sizeof(*member));
    mr_make_token(member->session_id);
    mr_copy(member->name, sizeof(member->name), name != NULL && name[0] != '\0' ? name : "Listener");
    member->owner = owner;
    member->online = true;
    mr_copy(out_session, MR_TOKEN_LEN, member->session_id);
    if (out_owner != NULL) {
        *out_owner = owner;
    }
    room->version++;
    return 0;
}

int mr_room_enqueue(mr_room_t *room, const mr_library_t *library, const char *track_id, const char *requested_by)
{
    mr_queue_item_t *item;

    if (room == NULL || library == NULL || mr_library_find_track(library, track_id) == NULL) {
        return -ENOENT;
    }
    if (room->queue_count >= MR_MAX_QUEUE) {
        return -ENOSPC;
    }
    item = &room->queue[room->queue_count++];
    memset(item, 0, sizeof(*item));
    mr_copy(item->track_id, sizeof(item->track_id), track_id);
    mr_copy(item->requested_by, sizeof(item->requested_by), requested_by != NULL ? requested_by : "");
    if (room->current_track_id[0] == '\0') {
        mr_copy(room->current_track_id, sizeof(room->current_track_id), track_id);
        room->state = MR_PLAY_PAUSED;
    }
    room->version++;
    return 0;
}

int mr_room_play(mr_room_t *room, const char *owner_token, int64_t now_ms)
{
    if (room == NULL || !mr_room_token_is_owner(room, owner_token)) {
        return -EACCES;
    }
    if (room->current_track_id[0] == '\0' && room->queue_count > 0u) {
        mr_copy(room->current_track_id, sizeof(room->current_track_id), room->queue[0].track_id);
    }
    if (room->current_track_id[0] == '\0') {
        return -ENOENT;
    }
    room->state = MR_PLAY_PLAYING;
    room->started_at_ms = now_ms - room->position_ms;
    room->version++;
    return 0;
}

int mr_room_pause(mr_room_t *room, const char *owner_token, int64_t now_ms)
{
    if (room == NULL || !mr_room_token_is_owner(room, owner_token)) {
        return -EACCES;
    }
    if (room->state == MR_PLAY_PLAYING) {
        room->position_ms = now_ms - room->started_at_ms;
    }
    room->state = MR_PLAY_PAUSED;
    room->version++;
    return 0;
}

int mr_room_seek(mr_room_t *room, const char *owner_token, int64_t position_ms, int64_t now_ms)
{
    if (room == NULL || !mr_room_token_is_owner(room, owner_token) || position_ms < 0) {
        return -EACCES;
    }
    room->position_ms = position_ms;
    if (room->state == MR_PLAY_PLAYING) {
        room->started_at_ms = now_ms - position_ms;
    }
    room->version++;
    return 0;
}

int mr_room_vote_skip(mr_room_t *room, const char *session_id)
{
    int online = 0;
    int votes;
    size_t i;

    if (room == NULL || session_id == NULL || room->queue_count == 0u) {
        return -EINVAL;
    }
    for (i = 0u; i < room->member_count; i++) {
        if (room->members[i].online) {
            online++;
        }
    }
    room->queue[0].votes++;
    votes = room->queue[0].votes;
    if (votes > online / 2) {
        memmove(&room->queue[0], &room->queue[1], (room->queue_count - 1u) * sizeof(room->queue[0]));
        room->queue_count--;
        room->current_track_id[0] = '\0';
        if (room->queue_count > 0u) {
            mr_copy(room->current_track_id, sizeof(room->current_track_id), room->queue[0].track_id);
        }
        room->position_ms = 0;
        room->started_at_ms = mr_now_ms();
    }
    room->version++;
    return 0;
}

int mr_room_snapshot_json(const mr_room_t *room, const mr_library_t *library, lt_buf_t *out)
{
    size_t i;
    int rc;
    const char *state = "stopped";

    if (room == NULL || library == NULL || out == NULL) {
        return -EINVAL;
    }
    if (room->state == MR_PLAY_PLAYING) {
        state = "playing";
    } else if (room->state == MR_PLAY_PAUSED) {
        state = "paused";
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "version", (int64_t)room->version, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", state, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "current_track_id", room->current_track_id, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "position_ms", room->position_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "started_at_ms", room->started_at_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "server_time_ms", mr_now_ms(), true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"queue\":[");
    if (rc != 0) {
        return rc;
    }
    for (i = 0u; i < room->queue_count; i++) {
        const mr_track_t *track = mr_library_find_track(library, room->queue[i].track_id);
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
            if (rc != 0) {
                return rc;
            }
        }
        rc = lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "track_id", room->queue[i].track_id, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "title", track != NULL ? track->title : "", true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "requested_by", room->queue[i].requested_by, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "votes", room->queue[i].votes, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
        if (rc != 0) {
            return rc;
        }
    }
    rc = lt_buf_append_cstr(out, "],\"members\":[");
    if (rc != 0) {
        return rc;
    }
    for (i = 0u; i < room->member_count; i++) {
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
            if (rc != 0) {
                return rc;
            }
        }
        rc = lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", room->members[i].name, false);
        rc = rc != 0 ? rc : lt_json_append_key_bool(out, "owner", room->members[i].owner, true);
        rc = rc != 0 ? rc : lt_json_append_key_bool(out, "online", room->members[i].online, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
        if (rc != 0) {
            return rc;
        }
    }
    return lt_buf_append_cstr(out, "]}");
}
