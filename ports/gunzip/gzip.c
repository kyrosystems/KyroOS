#include "gzip.h"
#include "puff.h"

static uint32_t le16(const uint8_t *p) {
    return p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p) {
    return le16(p) | (le16(p+2) << 16);
}

static uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t crc = 0xffffffffu;
    while (n--) {
        crc ^= *p++;
        for (int i=0; i<8; i++) crc = (crc>>1) ^ ((0u-(crc&1u)) & 0xedb88320u);
    }
    return ~crc;
}

int gzip_decode(const uint8_t *input, size_t size, uint8_t *out, size_t capacity,
                size_t *written) {
    if (!input || !size || !out || !written) return 1;
    size_t offset = 0, used = 0;
    while (offset < size) {
        const uint8_t *head = input + offset;
        if (size-offset < 10 || head[0]!=31 || head[1]!=139 || head[2]!=8) return 1;
        unsigned flags = head[3];
        if (flags & 0xe0) return 1;
        offset += 10;
        if (flags & 4) {
            if (size-offset < 2) return 1;
            unsigned extra = le16(input+offset);
            offset += 2;
            if (size-offset < extra) return 1;
            offset += extra;
        }
        // Never use the archive's file name as a filesystem path.
        for (unsigned bit=8; bit<=16; bit<<=1) {
            if (!(flags & bit)) continue;
            while (offset < size && input[offset]) offset++;
            if (offset == size) return 1;
            offset++;
        }
        if (flags & 2) {
            if (size-offset < 2 ||
                le16(input+offset) != (crc32(head,(input+offset)-head)&65535u)) return 1;
            offset += 2;
        }
        if (size-offset < 8) return 1;
        unsigned long compressed = size-offset-8, expanded = capacity-used;
        if (puff(out+used,&expanded,input+offset,&compressed)) return 1;
        offset += compressed;
        if (le32(input+offset+4) != expanded ||
            le32(input+offset) != crc32(out+used,expanded)) return 1;
        offset += 8;
        used += expanded;
    }
    *written = used;
    return 0;
}
