#ifndef KYRO_GZIP_H
#define KYRO_GZIP_H
#include <stdint.h>
#include <stddef.h>

#define GZIP_LIMIT (8u * 1024 * 1024)

// Decode every RFC 1952 member. On success return zero and set *written.
int gzip_decode(const uint8_t *input, size_t size, uint8_t *out, size_t capacity,
                size_t *written);
#endif
