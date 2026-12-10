#ifndef KYRO_ROOT_H
#define KYRO_ROOT_H
#include <stdint.h>
#include <stddef.h>

/* Version 3 reserves two alternating checkpoint banks after the KyroFS
 * block groups. All offsets are relative to the second MBR partition. */
#define KR_MAGIC 0x33544f4f52594bULL
#define KR_INSTALL_INFO 0x4b52u /* only an identified, unmounted primary IDE disk */
#define KR_MARKER "/etc/kyro-root"
#define KR_SECTOR 512u
#define KR_MAX_BANK (64u * 1024u * 1024u)
typedef struct {
    uint64_t magic, volume;
    uint32_t first_block, bank_blocks;
} kr_layout;
typedef struct {
    uint64_t magic, volume, generation;
    uint32_t bytes, checksum, header_crc;
    uint8_t padding[476];
} kr_header;
_Static_assert(sizeof(kr_header)==KR_SECTOR, "single-sector commit record");

static inline kr_layout kr_geometry(uint64_t blocks, uint64_t id) {
    // Limit memory consumption during recovery. Leave at least 1/4 of
    // the partition for the superblock, journal, groups and future growth.
    uint64_t bank = blocks * 3 / 8;
    if (bank > KR_MAX_BANK/4096) bank = KR_MAX_BANK/4096;
    return (kr_layout){KR_MAGIC,id,blocks-2*bank,bank};
}

static inline uint32_t kr_crc(const void *p, size_t n) {
    const uint8_t *s = p;
    uint32_t crc = 0xffffffffu;
    while (n--) {
        crc ^= *s++;
        for (int i=0;i<8;i++) crc = (crc>>1) ^ (0xedb88320u & -(crc&1));
    }
    return ~crc;
}
#endif
