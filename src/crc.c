#include <tools/crc.h>

uint16_t lt_crc16_modbus(const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    uint16_t crc = 0xffffu;
    size_t i;

    if (bytes == NULL && len > 0u) {
        return 0u;
    }
    for (i = 0u; i < len; i++) {
        unsigned bit;
        crc ^= bytes[i];
        for (bit = 0u; bit < 8u; bit++) {
            if ((crc & 1u) != 0u) {
                crc = (uint16_t)((crc >> 1u) ^ 0xa001u);
            } else {
                crc >>= 1u;
            }
        }
    }
    return crc;
}
