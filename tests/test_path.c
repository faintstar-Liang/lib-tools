#include <tools/path.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char out[256];

    CHECK(lt_path_normalize_relative("music//album/./song.mp3", out, sizeof(out)) == 0);
    CHECK(strcmp(out, "music/album/song.mp3") == 0);
    CHECK(lt_path_normalize_relative("../secret", out, sizeof(out)) < 0);
    CHECK(lt_path_join_under_root("/srv/music/", "a/b.ogg", out, sizeof(out)) == 0);
    CHECK(strcmp(out, "/srv/music/a/b.ogg") == 0);
    CHECK(strcmp(lt_path_mime_type("x.mp3"), "audio/mpeg") == 0);
    CHECK(lt_path_has_audio_extension("x.flac"));
    CHECK(!lt_path_has_audio_extension("x.txt"));
    return 0;
}
