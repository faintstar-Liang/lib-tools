#include <tools/ws.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char accept[29];
    lt_buf_t *buf = NULL;
    lt_ws_frame_t frame;
    size_t consumed = 0u;
    char payload[16];
    const unsigned char masked_text[] = {
        0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d,
        0x7f, 0x9f, 0x4d, 0x51, 0x58
    };

    CHECK(lt_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept) == 0);
    CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
    CHECK(lt_ws_parse_frame(masked_text, sizeof(masked_text), &frame, &consumed) == 0);
    CHECK(consumed == sizeof(masked_text));
    CHECK(frame.opcode == LT_WS_TEXT);
    CHECK(lt_ws_unmask_payload(&frame, masked_text, payload, sizeof(payload)) == 0);
    CHECK(strcmp(payload, "Hello") == 0);
    CHECK(lt_buf_new(0u, &buf) == 0);
    CHECK(lt_ws_append_text(buf, "ok") == 0);
    CHECK((unsigned char)lt_buf_data(buf)[0] == 0x81u);
    CHECK((unsigned char)lt_buf_data(buf)[1] == 0x02u);
    lt_buf_clear(buf);
    CHECK(lt_ws_append_binary(buf, "\x01\x02\x00", 3u) == 0);
    CHECK((unsigned char)lt_buf_data(buf)[0] == 0x82u);
    CHECK((unsigned char)lt_buf_data(buf)[1] == 0x03u);
    CHECK((unsigned char)lt_buf_data(buf)[2] == 0x01u);
    CHECK((unsigned char)lt_buf_data(buf)[3] == 0x02u);
    CHECK((unsigned char)lt_buf_data(buf)[4] == 0x00u);
    lt_buf_free(buf);
    return 0;
}
