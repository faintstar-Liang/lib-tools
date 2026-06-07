#include <tools/crc.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    static const unsigned char request[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0a};

    CHECK(lt_crc16_modbus(request, sizeof(request)) == 0xcdc5u);
    return 0;
}
