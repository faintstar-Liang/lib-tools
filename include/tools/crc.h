#ifndef LT_CRC_H
#define LT_CRC_H

#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API uint16_t lt_crc16_modbus(const void *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif
