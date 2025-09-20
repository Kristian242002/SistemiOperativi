#ifndef SHA_UTILS_H
#define SHA_UTILS_H

#include <stddef.h>
#include <stdint.h>
#include "common.h"

void sha256_buffer(const uint8_t *data, size_t len, char out_hex[HASH_HEX_LEN]);

#endif
