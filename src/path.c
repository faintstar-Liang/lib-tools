#include <tools/path.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static bool lt_path_is_sep(char c)
{
    return c == '/' || c == '\\';
}

static const char *lt_path_ext(const char *path)
{
    const char *dot;
    const char *slash;

    if (path == NULL) {
        return "";
    }

    dot = strrchr(path, '.');
    slash = strrchr(path, '/');
    if (dot == NULL || (slash != NULL && dot < slash)) {
        return "";
    }

    return dot;
}

bool lt_path_is_safe_relative(const char *path)
{
    char normalized[1024];

    return lt_path_normalize_relative(path, normalized, sizeof(normalized)) == 0;
}

int lt_path_normalize_relative(const char *path, char *out, size_t out_size)
{
    size_t out_len = 0u;
    const char *cursor;

    if (path == NULL || out == NULL || out_size == 0u || path[0] == '\0' || lt_path_is_sep(path[0])) {
        return -EINVAL;
    }
    if (strstr(path, "://") != NULL) {
        return -EINVAL;
    }

    cursor = path;
    while (*cursor != '\0') {
        const char *start;
        size_t len;

        while (lt_path_is_sep(*cursor)) {
            cursor++;
        }
        start = cursor;
        while (*cursor != '\0' && !lt_path_is_sep(*cursor)) {
            cursor++;
        }
        len = (size_t)(cursor - start);
        if (len == 0u || (len == 1u && start[0] == '.')) {
            continue;
        }
        if ((len == 2u && start[0] == '.' && start[1] == '.') || memchr(start, '\0', len) != NULL) {
            return -EINVAL;
        }
        if (out_len != 0u) {
            if (out_len + 1u >= out_size) {
                return -ENAMETOOLONG;
            }
            out[out_len++] = '/';
        }
        if (out_len + len >= out_size) {
            return -ENAMETOOLONG;
        }
        memcpy(out + out_len, start, len);
        out_len += len;
    }

    if (out_len == 0u) {
        return -EINVAL;
    }
    out[out_len] = '\0';
    return 0;
}

int lt_path_join_under_root(const char *root, const char *relative, char *out, size_t out_size)
{
    char normalized[1024];
    int len;
    size_t root_len;

    if (root == NULL || root[0] == '\0' || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (lt_path_normalize_relative(relative, normalized, sizeof(normalized)) != 0) {
        return -EINVAL;
    }

    root_len = strlen(root);
    while (root_len > 1u && root[root_len - 1u] == '/') {
        root_len--;
    }

    len = snprintf(out, out_size, "%.*s/%s", (int)root_len, root, normalized);
    if (len < 0 || (size_t)len >= out_size) {
        return -ENAMETOOLONG;
    }

    return 0;
}

const char *lt_path_mime_type(const char *path)
{
    const char *ext = lt_path_ext(path);

    if (strcasecmp(ext, ".html") == 0 || strcasecmp(ext, ".htm") == 0) {
        return "text/html; charset=utf-8";
    }
    if (strcasecmp(ext, ".css") == 0) {
        return "text/css; charset=utf-8";
    }
    if (strcasecmp(ext, ".js") == 0) {
        return "application/javascript; charset=utf-8";
    }
    if (strcasecmp(ext, ".json") == 0) {
        return "application/json; charset=utf-8";
    }
    if (strcasecmp(ext, ".mp3") == 0) {
        return "audio/mpeg";
    }
    if (strcasecmp(ext, ".ogg") == 0 || strcasecmp(ext, ".oga") == 0) {
        return "audio/ogg";
    }
    if (strcasecmp(ext, ".flac") == 0) {
        return "audio/flac";
    }
    if (strcasecmp(ext, ".wav") == 0) {
        return "audio/wav";
    }
    if (strcasecmp(ext, ".m4a") == 0 || strcasecmp(ext, ".mp4") == 0) {
        return "audio/mp4";
    }
    if (strcasecmp(ext, ".m3u") == 0 || strcasecmp(ext, ".m3u8") == 0) {
        return "audio/x-mpegurl";
    }
    if (strcasecmp(ext, ".svg") == 0) {
        return "image/svg+xml";
    }

    return "application/octet-stream";
}

bool lt_path_has_audio_extension(const char *path)
{
    const char *ext = lt_path_ext(path);
    const char *mime;

    if (strcasecmp(ext, ".m3u") == 0 || strcasecmp(ext, ".m3u8") == 0) {
        return false;
    }
    mime = lt_path_mime_type(path);
    return strncmp(mime, "audio/", 6u) == 0;
}
