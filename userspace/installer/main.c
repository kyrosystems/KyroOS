#include "kyroolib.h"
#include <kyro_root.h>
#include <account.h>
#include "limine-bios-hdd.h"

#define SECTOR_SIZE 512
#define CLUSTER_SECTORS 1
#define CLUSTER_SIZE (CLUSTER_SECTORS * SECTOR_SIZE) // 512 bytes (>= 65525 clusters -> valid FAT32)
#define RESERVED_SECTORS 32
#define FAT_LABEL "KYROOS_BOOT"

typedef struct {
    uint64_t total_sectors;
    uint32_t bytes_per_sector;
} inst_disk_info_t;

// ============================================================================
// KyroFS Filesystem Definitions (Native KyroOS Filesystem)
// ============================================================================
#define KYROFS_MAGIC            0x4B59524F46533032ULL // "KYROFS02"
#define KYROFS_BLOCK_SIZE       4096
#define KYROFS_BLOCKS_PER_GROUP 8192
#define KYROFS_ROOT_INODE       1
#define KYROFS_JOURNAL_SLOTS    64
#define KYROFS_MAX_EXTENTS      12
#define KYROFS_MODE_FILE        0x8000
#define KYROFS_MODE_DIR         0x4000

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t block_size;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_inodes;
    uint64_t free_inodes;
    uint64_t root_inode;
    uint32_t blocks_per_group;
    uint32_t inodes_per_group;
    uint32_t group_count;
    uint64_t group_desc_block;
    uint64_t journal_start;
    uint64_t journal_blocks;
    uint32_t journal_seq;
    uint32_t crc32;
    uint8_t  clean_unmount;
    uint8_t  reserved[411];
} __attribute__((packed)) kyrofs_superblock_t;

typedef struct {
    uint64_t block_bitmap_block;
    uint64_t inode_bitmap_block;
    uint64_t inode_table_block;
    uint64_t data_block_start;
    uint32_t group_blocks;
    uint32_t group_inodes;
    uint32_t free_blocks_in_group;
    uint32_t free_inodes_in_group;
    uint32_t crc32;
    uint32_t reserved;
} __attribute__((packed)) kyrofs_group_desc_t;

typedef struct {
    uint64_t start_block;
    uint64_t length;
} __attribute__((packed)) kyrofs_extent_t;

typedef struct {
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint64_t size;
    uint64_t blocks;
    uint64_t atime, mtime, ctime;
    uint32_t nlinks;
    uint32_t extent_count;
    kyrofs_extent_t extents[KYROFS_MAX_EXTENTS];
    uint32_t crc32;
    uint8_t  reserved[12];
} __attribute__((packed)) kyrofs_inode_t;

typedef struct {
    uint64_t inode;
    uint16_t rec_len;
    uint16_t name_len;
    uint8_t  file_type;
    uint8_t  reserved[3];
    char     name[240];
} __attribute__((packed)) kyrofs_dirent_t;

static uint32_t kyrofs_crc32(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (~((crc & 1) - 1)));
    }
    return ~crc;
}

// ============================================================================
// MBR Partition Table Entry (16 bytes)
// ============================================================================
typedef struct __attribute__((packed)) {
    uint8_t  boot_indicator; // 0x80 = bootable, 0x00 = not bootable
    uint8_t  start_head;
    uint8_t  start_sector;
    uint8_t  start_cylinder;
    uint8_t  partition_type; // 0x0C = FAT32 LBA / 0x83 = Linux / KyroFS native
    uint8_t  end_head;
    uint8_t  end_sector;
    uint8_t  end_cylinder;
    uint32_t start_lba;
    uint32_t sector_count;
} mbr_partition_t;

// Standard 8.3 FAT directory entry (32 bytes)
typedef struct __attribute__((packed)) {
    char     name[11];      // 8 name, 3 extension
    uint8_t  attr;          // 0x10 = directory, 0x20 = archive/file
    uint8_t  nt_res;
    uint8_t  crt_time_tenth;
    uint16_t crt_time;
    uint16_t crt_date;
    uint16_t lst_acc_date;
    uint16_t fst_clus_hi;
    uint16_t wrt_time;
    uint16_t wrt_date;
    uint16_t fst_clus_lo;
    uint32_t file_size;
} fat_dirent_t;

// Standard VFAT LFN directory entry (32 bytes)
typedef struct __attribute__((packed)) {
    uint8_t  seq_num;       // 1, 2, ... | 0x40 for last
    uint16_t name1[5];      // 5 UTF-16LE characters
    uint8_t  attr;          // 0x0F (read-only, hidden, system, volid)
    uint8_t  type;          // 0
    uint8_t  checksum;      // Checksum of 8.3 name
    uint16_t name2[6];      // 6 UTF-16LE characters
    uint16_t fst_clus_lo;   // 0
    uint16_t name3[2];      // 2 UTF-16LE characters
} fat_lfn_dirent_t;

// Global Disk and Boot Partition State
static int g_dfd = -1;
static uint32_t g_part1_lba = 2048;
static uint32_t g_part1_sectors = 131072; // 64 MB
static uint32_t g_part2_lba = 133120;
static uint32_t g_part2_sectors = 0;

static uint32_t g_sectors_per_fat = 1024;
static uint32_t g_fat1_lba = 0;
static uint32_t g_fat2_lba = 0;
static uint32_t g_data_lba = 0;
static uint32_t g_next_cluster = 3;

#define MAX_FAT_CACHE_ENTRIES (1024 * (SECTOR_SIZE / 4))
static uint32_t g_fat_table[MAX_FAT_CACHE_ENTRIES];
static uint8_t  g_io_chunk[65536];

#define MAX_DIR_CLUSTERS 32
typedef struct fat_name {
    struct fat_name *next;
    int first, last;
    char upper[];
} fat_name_t;

typedef struct {
    fat_name_t *names;
    uint32_t clusters[MAX_DIR_CLUSTERS];
    int cluster_count;
    int entry_count;
    uint8_t data[MAX_DIR_CLUSTERS * CLUSTER_SIZE];
} fat_dir_t;

static fat_dir_t g_dir_root;
static fat_dir_t g_dir_boot;
static fat_dir_t g_dir_limine;
static fat_dir_t g_dir_efi;
static fat_dir_t g_dir_efi_boot;
static fat_dir_t g_dir_bin;
static fat_dir_t g_dir_etc, g_dir_kpm;
static fat_dir_t g_dir_lib;
static fat_dir_t g_dir_modules;
static fat_dir_t g_dir_home;
static fat_dir_t g_dir_root_user;
static fat_dir_t g_dir_tmp;
static fat_dir_t g_dir_var;
static fat_dir_t g_dir_dev;
static fat_dir_t g_dir_proc;

static void lba_to_chs(uint32_t lba, uint8_t *head, uint8_t *sec, uint8_t *cyl) {
    const uint32_t spt = 63, heads = 255;
    if (lba >= 1023u * heads * spt) {
        *head = 254;
        *sec = 0xFF;
        *cyl = 0xFF;
        return;
    }
    uint32_t c = lba / (heads * spt);
    uint32_t temp = lba % (heads * spt);
    uint32_t h = temp / spt;
    uint32_t s = (temp % spt) + 1;
    *head = (uint8_t)h;
    *sec = (uint8_t)((s & 0x3F) | ((c >> 2) & 0xC0));
    *cyl = (uint8_t)(c & 0xFF);
}

static void read_input(char *buf, int max) {
    int idx = 0;
    while (idx < max - 1) {
        char ch = 0;
        int n = read(0, &ch, 1);
        if (n <= 0) continue;
        if (ch == '\r' || ch == '\n') {
            print("\n");
            print_flush();
            break;
        } else if (ch == '\b' || ch == 127) {
            if (idx > 0) {
                idx--;
                print("\b \b");
                print_flush();
            }
        } else {
            buf[idx++] = ch;
            char echo[2] = {ch, '\0'};
            print(echo);
            print_flush();
        }
    }
    buf[idx] = '\0';
}

static uint8_t calc_checksum(const char *short_name) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = (((sum & 1) << 7) | ((sum & 0xFE) >> 1)) + (uint8_t)short_name[i];
    }
    return sum;
}

static bool failed;
static kr_layout root_layout;

static bool used_short_name(const fat_dir_t *dir, const char name[11]) {
    for (int i=0;i<dir->entry_count;i++) {
        const uint8_t *e = dir->data + 32*i;
        if (e[11]!=0x0f && !memcmp(e,name,11)) return true;
    }
    return false;
}

static bool valid_fat_name(char *upper, const char *name) {
    size_t n = strlen(name);
    if (!n || n > 255 || name[n-1] == '.' || name[n-1] == ' ') return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = name[i];
        // The installer currently encodes one ASCII byte per UTF-16 code unit.
        if (c < 32 || c > 126 || strchr("\"*/:<>?\\|", c)) return false;
        upper[i] = (c >= 'a' && c <= 'z') ? c - 32 : c;
    }
    upper[n] = 0;
    const char *dot = strchr(upper, '.');
    size_t base = dot ? (size_t)(dot - upper) : n;
    if (base == 3 && (!memcmp(upper,"AUX",3) || !memcmp(upper,"CON",3) ||
                      !memcmp(upper,"NUL",3) || !memcmp(upper,"PRN",3))) return false;
    if (base == 4 && (!memcmp(upper,"LPT",3) || !memcmp(upper,"COM",3)) &&
        upper[3] >= '1' && upper[3] <= '9') return false;
    return true;
}

static bool short_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           strchr("!#$%&'()-@^_`{}~", c) != NULL;
}

// Reserve every literal 8.3 name before assigning any generated alias. A file
// such as ABCDEF~1 must keep that spelling regardless of enumeration order.
static bool short_name(char out[11], const char *upper, unsigned suffix) {
    const char *dot = strrchr(upper, '.');
    const char *end = dot ? dot : upper + strlen(upper);
    char tail[5];
    int digits = suffix ? snprintf(tail, sizeof tail, "~%u", suffix) : 0;
    int j = 0;
    memset(out,' ',11);
    for (const char *p = upper; p < end; p++) {
        if (short_char(*p) && j < 8 - digits) out[j++] = *p;
        else if (!suffix) return false;
    }
    if (!j && !suffix) return false;
    if (!j) out[j++] = '_';
    if (suffix) memcpy(out + j, tail, digits);
    j = 8;
    if (dot) for (const char *p = dot + 1; *p; p++) {
        if (short_char(*p) && j < 11) out[j++] = *p;
        else if (!suffix) return false;
    }
    return true;
}

static int finish_names(fat_dir_t *dir) {
    for (fat_name_t *name = dir->names; name; name = name->next) {
        char *alias = (char *)dir->data + name->last * 32;
        if (!alias[0]) {
            char candidate[11];
            unsigned suffix = 1;
            do {
                if (suffix > 999) return -1;
                short_name(candidate, name->upper, suffix++);
            } while (used_short_name(dir, candidate));
            memcpy(alias, candidate, 11);
        }
        uint8_t sum = calc_checksum(alias);
        for (int i = name->first; i < name->last; i++)
            dir->data[i * 32 + 13] = sum;
    }
    return 0;
}

static bool fat_space(uint32_t count) {
    uint32_t limit = 2 + (g_part2_lba - g_data_lba) / CLUSTER_SECTORS;
    if (limit > MAX_FAT_CACHE_ENTRIES) limit = MAX_FAT_CACHE_ENTRIES;
    return g_next_cluster <= limit && count <= limit - g_next_cluster;
}

static int dir_ensure_slot(fat_dir_t *dir) {
    int off = dir->entry_count * 32;
    if (off + 32 <= dir->cluster_count * CLUSTER_SIZE) return 0;
    if (dir->cluster_count >= MAX_DIR_CLUSTERS) return -1;
    if (!fat_space(1)) return -1;
    uint32_t nc = g_next_cluster++;
    uint32_t prev = dir->clusters[dir->cluster_count - 1];
    g_fat_table[prev] = nc;
    g_fat_table[nc] = 0x0FFFFFFF;
    dir->clusters[dir->cluster_count++] = nc;
    return 0;
}

static void dir_add_entry(fat_dir_t *dir, const char *name, uint8_t attr, uint32_t cluster, uint32_t size) {
    if (failed) return;
    int name_len = strlen(name);
    int lfn_entries = (name_len + 12) / 13;
    fat_name_t *entry = malloc(sizeof(*entry) + name_len + 1);
    if (!entry || !valid_fat_name(entry->upper, name)) {
        print("installer: invalid FAT name or insufficient memory\n");
        failed = true;
        return;
    }
    for (fat_name_t *other = dir->names; other; other = other->next) {
        if (!strcmp(other->upper, entry->upper)) {
            printf("installer: duplicate FAT name: %s\n", name);
            failed = true;
            return;
        }
    }
    if (dir->entry_count + lfn_entries + 1 > (int)sizeof(dir->data) / 32) {
        print("installer: FAT directory full\n");
        failed = true;
        return;
    }
    entry->first = dir->entry_count;
    entry->last = entry->first + lfn_entries;
    entry->next = dir->names;
    dir->names = entry;

    for (int l = lfn_entries; l >= 1; l--) {
        if (dir_ensure_slot(dir) != 0) { failed = true; return; }
        fat_lfn_dirent_t lfn;
        memset(&lfn, 0xFF, sizeof(lfn));
        lfn.seq_num = (uint8_t)l | (l == lfn_entries ? 0x40 : 0x00);
        lfn.attr = 0x0F;
        lfn.type = 0;
        lfn.checksum = 0; // Filled by finish_names().
        lfn.fst_clus_lo = 0;

        int base = (l - 1) * 13;
        for (int i = 0; i < 5; i++) {
            int char_idx = base + i;
            if (char_idx < name_len) lfn.name1[i] = (uint8_t)name[char_idx];
            else if (char_idx == name_len) lfn.name1[i] = 0;
            else lfn.name1[i] = 0xFFFF;
        }
        for (int i = 0; i < 6; i++) {
            int char_idx = base + 5 + i;
            if (char_idx < name_len) lfn.name2[i] = (uint8_t)name[char_idx];
            else if (char_idx == name_len) lfn.name2[i] = 0;
            else lfn.name2[i] = 0xFFFF;
        }
        for (int i = 0; i < 2; i++) {
            int char_idx = base + 11 + i;
            if (char_idx < name_len) lfn.name3[i] = (uint8_t)name[char_idx];
            else if (char_idx == name_len) lfn.name3[i] = 0;
            else lfn.name3[i] = 0xFFFF;
        }

        int off = dir->entry_count * 32;
        memcpy(dir->data + off, &lfn, 32);
        dir->entry_count++;
    }

    if (dir_ensure_slot(dir) != 0) { failed = true; return; }
    fat_dirent_t de;
    memset(&de, 0, sizeof(de));
    char literal[11];
    if (short_name(literal, entry->upper, 0)) memcpy(de.name, literal, 11);
    de.attr = attr;
    de.fst_clus_hi = (uint16_t)(cluster >> 16);
    de.fst_clus_lo = (uint16_t)(cluster & 0xFFFF);
    de.file_size = size;

    int off = dir->entry_count * 32;
    memcpy(dir->data + off, &de, 32);
    dir->entry_count++;
}

static void init_fat_dir(fat_dir_t *dir, uint32_t cluster, uint32_t parent_cluster) {
    memset(dir, 0, sizeof(*dir));
    dir->clusters[0] = cluster;
    dir->cluster_count = 1;
    dir->entry_count = 0;

    if (cluster != 2) {
        fat_dirent_t dot;
        memset(&dot, 0, sizeof(dot));
        memset(dot.name, ' ', 11);
        dot.name[0] = '.';
        dot.attr = 0x10;
        dot.fst_clus_hi = (uint16_t)(cluster >> 16);
        dot.fst_clus_lo = (uint16_t)(cluster & 0xFFFF);
        memcpy(dir->data, &dot, 32);
        dir->entry_count++;

        fat_dirent_t dotdot;
        memset(&dotdot, 0, sizeof(dotdot));
        memset(dotdot.name, ' ', 11);
        dotdot.name[0] = '.'; dotdot.name[1] = '.';
        dotdot.attr = 0x10;
        if (parent_cluster == 2) parent_cluster = 0; // FAT root parent
        dotdot.fst_clus_hi = (uint16_t)(parent_cluster >> 16);
        dotdot.fst_clus_lo = (uint16_t)(parent_cluster & 0xFFFF);
        memcpy(dir->data + 32, &dotdot, 32);
        dir->entry_count++;
    }
}

static int write_exact_at(int fd, int64_t offset, const void *data, size_t size) {
    if (failed || lseek(fd, offset, SEEK_SET) < 0) { failed = true; return -1; }
    const uint8_t *p = (const uint8_t *)data;
    size_t done = 0;
    while (done < size) {
        size_t chunk = size - done;
        if (chunk > 65536) chunk = 65536;
        int w = write(fd, p + done, chunk);
        if (w <= 0) { failed = true; return -1; }
        done += (size_t)w;
    }
    return 0;
}

// Keep exactly the bytes validated during preflight. No source file is
// reopened, and no new allocation is needed once disk writes have started.
typedef struct fat_file {
    struct fat_file *next;
    uint32_t start, bytes;
    uint8_t data[];
} fat_file_t;
static fat_file_t *files, **next_file = &files;

static fat_file_t *stage_file(fat_dir_t *dir, const char *name, uint32_t size) {
    if (failed || !size) return NULL;
    uint32_t count = 1 + (size - 1) / CLUSTER_SIZE;
    if (!fat_space(count)) {
        print("installer: FAT partition full\n");
        failed = true;
        return NULL;
    }
    uint32_t bytes = count * CLUSTER_SIZE;
    fat_file_t *f = malloc(sizeof(*f) + bytes);
    if (!f) {
        print("installer: insufficient staging memory\n");
        failed = true;
        return NULL;
    }
    f->next = NULL;
    f->start = g_next_cluster;
    f->bytes = bytes;
    memset(f->data + size, 0, bytes - size);
    *next_file = f;
    next_file = &f->next;
    g_next_cluster += count;
    for (uint32_t c = f->start; c < g_next_cluster; c++)
        g_fat_table[c] = (c + 1 == g_next_cluster) ? 0x0FFFFFFF : c + 1;
    dir_add_entry(dir, name, 0x20, f->start, size);
    return failed ? NULL : f;
}

static int install_file_to_fat(const char *src, fat_dir_t *dir, const char *name) {
    int fd = open(src, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !st.st_size ||
        st.st_size > g_part1_sectors * SECTOR_SIZE) {
        close(fd);
        return -1;
    }
    fat_file_t *f = stage_file(dir, name, st.st_size);
    uint32_t got = 0;
    while (f && got < st.st_size) {
        int n = read(fd, f->data + got, st.st_size - got);
        if (n <= 0) break;
        got += n;
    }
    close(fd);
    return got == st.st_size ? 0 : -1;
}

static void install_buffer_to_fat(const void *data, uint32_t size, fat_dir_t *dir, const char *name) {
    fat_file_t *f = stage_file(dir, name, size);
    if (f) memcpy(f->data, data, size);
    else failed = true;
}

static void flush_fat_dir(fat_dir_t *dir) {
    for (int i = 0; i < dir->cluster_count; i++) {
        uint32_t lba = g_data_lba + (dir->clusters[i] - 2) * CLUSTER_SECTORS;
        write_exact_at(g_dfd, (int64_t)lba * SECTOR_SIZE,
                       dir->data + (size_t)i * CLUSTER_SIZE, CLUSTER_SIZE);
    }
}

// ============================================================================
// KyroFS Formatter (Native Filesystem Formatter on /dev/sda2)
// ============================================================================
static int write_zero_blocks(int fd, uint32_t part2_lba, uint64_t start_block, uint64_t num_blocks) {
    memset(g_io_chunk, 0, sizeof(g_io_chunk));
    const uint64_t max_batch = sizeof(g_io_chunk) / KYROFS_BLOCK_SIZE; // 16 blocks = 64KB
    uint64_t done = 0;
    while (done < num_blocks) {
        uint64_t batch = num_blocks - done;
        if (batch > max_batch) batch = max_batch;
        int64_t off = ((int64_t)part2_lba + (int64_t)(start_block + done) * 8) * SECTOR_SIZE;
        if (lseek(fd, off, SEEK_SET) < 0) return -1;
        size_t bytes = (size_t)(batch * KYROFS_BLOCK_SIZE);
        if (write(fd, g_io_chunk, bytes) != (int)bytes) return -1;
        done += batch;
    }
    return 0;
}

static int format_kyrofs_partition(int fd, uint32_t part2_lba, uint32_t part2_sectors) {
    uint64_t total_blocks = root_layout.first_block;
    if (total_blocks < 512 || total_blocks + 2ull*root_layout.bank_blocks > part2_sectors/8) return -1;
    uint32_t max_groups = KYROFS_BLOCK_SIZE / (uint32_t)sizeof(kyrofs_group_desc_t);
    if (max_groups > 64) max_groups = 64;

    uint32_t bpg = KYROFS_BLOCKS_PER_GROUP;
    if (total_blocks > (uint64_t)bpg * max_groups) {
        bpg = (uint32_t)((total_blocks + max_groups - 1) / max_groups);
        if (bpg > KYROFS_BLOCK_SIZE * 8) bpg = KYROFS_BLOCK_SIZE * 8; // 32768 max bits per bitmap block
    }

    uint32_t group_count = (uint32_t)((total_blocks + bpg - 1) / bpg);
    if (group_count == 0) group_count = 1;
    if (group_count > max_groups) group_count = max_groups;

    uint64_t total_inodes = total_blocks / 16;
    if (total_inodes < 64ULL * group_count) total_inodes = 64ULL * group_count;
    if (total_inodes > 1024ULL * group_count) total_inodes = 1024ULL * group_count;
    uint32_t inodes_per_group = (uint32_t)(total_inodes / group_count);
    total_inodes = (uint64_t)inodes_per_group * group_count;

    kyrofs_superblock_t sb;
    memset(&sb, 0, sizeof(sb));
    sb.magic = KYROFS_MAGIC;
    sb.version = 3;
    memcpy(sb.reserved,&root_layout,sizeof root_layout);
    sb.block_size = KYROFS_BLOCK_SIZE;
    sb.total_blocks = total_blocks;
    sb.blocks_per_group = bpg;
    sb.group_count = group_count;
    sb.total_inodes = total_inodes;
    sb.inodes_per_group = inodes_per_group;
    sb.root_inode = KYROFS_ROOT_INODE;
    sb.journal_blocks = KYROFS_JOURNAL_SLOTS * 2; // 128 blocks
    sb.journal_seq = 0;
    sb.clean_unmount = 1;

    uint64_t cursor = 1;
    sb.group_desc_block = cursor++;
    sb.journal_start = cursor;
    cursor += sb.journal_blocks;

    static kyrofs_group_desc_t groups[64];
    memset(groups, 0, sizeof(kyrofs_group_desc_t) * group_count);

    uint32_t per_inode_block = KYROFS_BLOCK_SIZE / sizeof(kyrofs_inode_t);
    uint64_t inode_table_blocks_per_group = (inodes_per_group + per_inode_block - 1) / per_inode_block;

    // Divide the usable blocks evenly. Rounding the last group down to
    // zero would otherwise place its metadata outside the formatted region.
    uint64_t blocks_left = total_blocks - cursor;
    if (blocks_left/group_count <= 2+inode_table_blocks_per_group ||
        (blocks_left+group_count-1)/group_count > KYROFS_BLOCK_SIZE*8) return -1;
    for (uint32_t g = 0; g < group_count; g++) {
        uint64_t group_span = blocks_left / (group_count-g);
        groups[g].block_bitmap_block = cursor++;
        groups[g].inode_bitmap_block = cursor++;
        groups[g].inode_table_block = cursor;
        cursor += inode_table_blocks_per_group;
        groups[g].data_block_start = cursor;

        uint64_t meta_blocks = 2 + inode_table_blocks_per_group;
        uint64_t data_blocks = (group_span > meta_blocks) ? (group_span - meta_blocks) : 0;
        groups[g].group_blocks = (uint32_t)data_blocks;
        groups[g].group_inodes = inodes_per_group;
        groups[g].free_blocks_in_group = (uint32_t)data_blocks;
        groups[g].free_inodes_in_group = inodes_per_group;
        cursor += data_blocks;
        blocks_left = (total_blocks > cursor) ? (total_blocks - cursor) : 0;
    }

    sb.free_blocks = 0;
    sb.free_inodes = sb.total_inodes;
    for (uint32_t g = 0; g < group_count; g++) sb.free_blocks += groups[g].free_blocks_in_group;

    if (fd < 0) return 0; // Layout-only pass before opening the disk for writing.

    // Empty commit sectors prevent a previous installation from being replayed.
    uint8_t empty[SECTOR_SIZE]={0};
    for (unsigned i=0;i<2;i++)
        write_exact_at(fd,(uint64_t)part2_lba*SECTOR_SIZE +
                       (total_blocks+i*root_layout.bank_blocks)*KYROFS_BLOCK_SIZE,empty,sizeof empty);
    kr_header initial={.magic=KR_MAGIC,.volume=root_layout.volume,.generation=1};
    initial.header_crc=kr_crc(&initial,sizeof initial);
    write_exact_at(fd,(uint64_t)part2_lba*SECTOR_SIZE+total_blocks*KYROFS_BLOCK_SIZE,&initial,sizeof initial);
    if (failed) return -1;

    // Zero all group metadata regions and journal in large 64KB batches
    for (uint32_t g = 0; g < group_count; g++) {
        if (write_zero_blocks(fd, part2_lba, groups[g].block_bitmap_block,
                              2 + inode_table_blocks_per_group) != 0) {
            return -1;
        }
    }
    if (write_zero_blocks(fd, part2_lba, sb.journal_start, sb.journal_blocks) != 0) {
        return -1;
    }

    // Allocate root inode (bit 0 in inode bitmap)
    uint8_t inode_bm[KYROFS_BLOCK_SIZE];
    memset(inode_bm, 0, sizeof(inode_bm));
    inode_bm[0] |= 1;
    write_exact_at(fd, ((int64_t)part2_lba + (int64_t)groups[0].inode_bitmap_block * 8) * SECTOR_SIZE,
                   inode_bm, KYROFS_BLOCK_SIZE);
    groups[0].free_inodes_in_group--;
    sb.free_inodes--;

    // Allocate root data block (bit 0 in block bitmap)
    uint8_t block_bm[KYROFS_BLOCK_SIZE];
    memset(block_bm, 0, sizeof(block_bm));
    block_bm[0] |= 1;
    write_exact_at(fd, ((int64_t)part2_lba + (int64_t)groups[0].block_bitmap_block * 8) * SECTOR_SIZE,
                   block_bm, KYROFS_BLOCK_SIZE);
    groups[0].free_blocks_in_group--;
    sb.free_blocks--;

    uint64_t root_data_blk = groups[0].data_block_start;

    // Write root directory entries: "." and ".."
    uint8_t dir_buf[KYROFS_BLOCK_SIZE];
    memset(dir_buf, 0, sizeof(dir_buf));
    kyrofs_dirent_t *de1 = (kyrofs_dirent_t *)dir_buf;
    de1->inode = 1;
    de1->rec_len = sizeof(kyrofs_dirent_t);
    de1->name_len = 1;
    de1->file_type = 2;
    strcpy(de1->name, ".");

    kyrofs_dirent_t *de2 = (kyrofs_dirent_t *)(dir_buf + sizeof(kyrofs_dirent_t));
    de2->inode = 1;
    de2->rec_len = sizeof(kyrofs_dirent_t);
    de2->name_len = 2;
    de2->file_type = 2;
    strcpy(de2->name, "..");

    write_exact_at(fd, ((int64_t)part2_lba + (int64_t)root_data_blk * 8) * SECTOR_SIZE,
                   dir_buf, KYROFS_BLOCK_SIZE);

    // Write root inode in Inode Table
    uint8_t inotbl_buf[KYROFS_BLOCK_SIZE];
    memset(inotbl_buf, 0, sizeof(inotbl_buf));
    kyrofs_inode_t *r_ino = (kyrofs_inode_t *)inotbl_buf;
    r_ino->mode = KYROFS_MODE_DIR | 0755;
    r_ino->uid = 0;
    r_ino->gid = 0;
    r_ino->size = sizeof(kyrofs_dirent_t) * 2;
    r_ino->blocks = 1;
    r_ino->atime = 1773000000ULL;
    r_ino->mtime = 1773000000ULL;
    r_ino->ctime = 1773000000ULL;
    r_ino->nlinks = 2;
    r_ino->extent_count = 1;
    r_ino->extents[0].start_block = root_data_blk;
    r_ino->extents[0].length = 1;
    r_ino->crc32 = 0;
    r_ino->crc32 = kyrofs_crc32(r_ino, sizeof(*r_ino));

    write_exact_at(fd, ((int64_t)part2_lba + (int64_t)groups[0].inode_table_block * 8) * SECTOR_SIZE,
                   inotbl_buf, KYROFS_BLOCK_SIZE);

    // Write group descriptors (fits safely in 1 block because group_count <= max_groups)
    uint8_t gd_buf[KYROFS_BLOCK_SIZE];
    memset(gd_buf, 0, sizeof(gd_buf));
    for (uint32_t g = 0; g < group_count; g++) {
        groups[g].crc32 = 0;
        groups[g].crc32 = kyrofs_crc32(&groups[g], sizeof(kyrofs_group_desc_t));
    }
    memcpy(gd_buf, groups, sizeof(kyrofs_group_desc_t) * group_count);
    write_exact_at(fd, ((int64_t)part2_lba + (int64_t)sb.group_desc_block * 8) * SECTOR_SIZE,
                   gd_buf, KYROFS_BLOCK_SIZE);

    // Compute Superblock CRC32 and write Superblock to block 0
    uint8_t sb_buf[KYROFS_BLOCK_SIZE];
    memset(sb_buf, 0, sizeof(sb_buf));
    sb.crc32 = 0;
    sb.crc32 = kyrofs_crc32(&sb, sizeof(sb));
    memcpy(sb_buf, &sb, sizeof(sb));
    write_exact_at(fd, (int64_t)part2_lba * SECTOR_SIZE, sb_buf, KYROFS_BLOCK_SIZE);

    return 0;
}

static char limine_conf_buf[32768];
static int conf_len;

static int add_module(const char *path) {
    int available = sizeof(limine_conf_buf) - conf_len;
    int n = snprintf(limine_conf_buf+conf_len,available,"    module_path: boot():%s\n",path);
    if (n < 0 || n >= available) return -1;
    conf_len += n;
    return 0;
}

static int copy_directory(const char *path, fat_dir_t *dir, const char *suffix) {
    int fd = open(path,O_RDONLY);
    if (fd < 0) return -1;
    int index = 0, count = 0, rc;
    struct dirent e;
    while ((rc = readdir(fd,index++,&e)) > 0) {
        if (e.name[0] == '.') continue;
        size_t len = strlen(e.name), tail = strlen(suffix);
        if (len <= tail || strcmp(e.name+len-tail,suffix)) continue;
        char src[256];
        int n = snprintf(src,sizeof(src),"%s/%s",path,e.name);
        if (n < 0 || n >= (int)sizeof(src) || strchr(e.name,'/') || strchr(e.name,'\n') ||
            strchr(e.name,'\r') || install_file_to_fat(src,dir,e.name) || failed || add_module(src)) {
            rc = -1;
            break;
        }
        count++;
    }
    close(fd);
    return rc < 0 ? -1 : count;
}

// Parents precede children. The same list drives allocation, naming and flush.
static const struct {
    fat_dir_t *dir, *parent;
    const char *name;
} directories[] = {
    {&g_dir_root, NULL, NULL},
    {&g_dir_boot, &g_dir_root, "boot"},
    {&g_dir_limine, &g_dir_boot, "limine"},
    {&g_dir_efi, &g_dir_root, "EFI"},
    {&g_dir_efi_boot, &g_dir_efi, "BOOT"},
    {&g_dir_bin, &g_dir_root, "bin"},
    {&g_dir_etc, &g_dir_root, "etc"},
    {&g_dir_kpm, &g_dir_etc, "kpm"},
    {&g_dir_lib, &g_dir_root, "lib"},
    {&g_dir_modules, &g_dir_lib, "modules"},
    {&g_dir_home, &g_dir_root, "home"},
    {&g_dir_root_user, &g_dir_root, "root"},
    {&g_dir_tmp, &g_dir_root, "tmp"},
    {&g_dir_var, &g_dir_root, "var"},
    {&g_dir_dev, &g_dir_root, "dev"},
    {&g_dir_proc, &g_dir_root, "proc"},
};
#define DIR_COUNT (sizeof directories / sizeof directories[0])

static int prepare_fat(const char *shadow, const char *username) {
    g_sectors_per_fat = 1024;
    g_fat1_lba = g_part1_lba + RESERVED_SECTORS;
    g_fat2_lba = g_fat1_lba + g_sectors_per_fat;
    g_data_lba = g_fat2_lba + g_sectors_per_fat;
    g_next_cluster = 3;

    memset(g_fat_table, 0, sizeof(g_fat_table));
    g_fat_table[0] = 0x0FFFFFF8;
    g_fat_table[1] = 0x0FFFFFFF;
    g_fat_table[2] = 0x0FFFFFFF;

    init_fat_dir(&g_dir_root, 2, 2);
    fat_dirent_t label = { .attr = 0x08 };
    memcpy(label.name, FAT_LABEL, 11);
    memcpy(g_dir_root.data, &label, sizeof label);
    g_dir_root.entry_count++;

    for (size_t i = 1; i < DIR_COUNT; i++) {
        if (!fat_space(1)) return -1;
        uint32_t cluster = g_next_cluster++;
        g_fat_table[cluster] = 0x0FFFFFFF;
        fat_dir_t *parent = directories[i].parent;
        init_fat_dir(directories[i].dir, cluster, parent->clusters[0]);
        dir_add_entry(parent, directories[i].name, 0x10, cluster, 0);
        if (failed) return -1;
    }

    if (access("/bin/init", R_OK) || access("/bin/session", R_OK) || access("/bin/sh", R_OK))
        return -1;
    if (install_file_to_fat("/boot/kernel.elf",&g_dir_boot,"kernel.elf") ||
        install_file_to_fat("/boot/limine/limine-bios.sys",&g_dir_limine,"limine-bios.sys") ||
        install_file_to_fat("/boot/limine/limine-bios.sys",&g_dir_root,"limine-bios.sys") ||
        install_file_to_fat("/boot/limine/BOOTX64.EFI",&g_dir_limine,"BOOTX64.EFI") ||
        install_file_to_fat("/boot/limine/BOOTX64.EFI",&g_dir_efi_boot,"BOOTX64.EFI")) return -1;

    conf_len = snprintf(limine_conf_buf, sizeof(limine_conf_buf),
        "timeout: 3\n\n/KyroOS Carbon\n    protocol: limine\n    path: boot():/boot/kernel.elf\n");
    install_buffer_to_fat(&root_layout,sizeof root_layout,&g_dir_etc,"kyro-root");
    if (add_module(KR_MARKER)) return -1;
    int installed_count = copy_directory("/bin",&g_dir_bin,"");
    if (installed_count < 1 || copy_directory("/lib/modules",&g_dir_modules,".ko") < 0 ||
        copy_directory("/etc/kpm",&g_dir_kpm,".kpm") < 0 ||
        install_file_to_fat("/etc/shellcheck.sh",&g_dir_etc,"shellcheck.sh") ||
        add_module("/etc/shellcheck.sh") ||
        install_file_to_fat("/etc/flowcheck.sh",&g_dir_etc,"flowcheck.sh") ||
        add_module("/etc/flowcheck.sh")) return -1;

    // Populate /etc/ files
    kyro_os_version_t osver;
    kyro_get_os_version(&osver);

    char osver_buf[256];
    snprintf(osver_buf, sizeof(osver_buf),
             "NAME=%s\nVERSION=%s\nCODENAME=%s\nBUILD=%s\nPRETTY_NAME=%s\n",
             osver.name, osver.version, osver.codename, osver.build, osver.pretty_name);
    install_buffer_to_fat(osver_buf, (uint32_t)strlen(osver_buf), &g_dir_etc, "os-version");

    char osrel[256];
    snprintf(osrel, sizeof(osrel),
             "NAME=\"%s\"\nVERSION=\"%s (%s)\"\nID=kyroos\nPRETTY_NAME=\"%s\"\n",
             osver.name, osver.version, osver.codename, osver.pretty_name);
    install_buffer_to_fat(osrel, (uint32_t)strlen(osrel), &g_dir_etc, "os-release");

    const char *issue = "\n\033[1;36m========================================\033[0m\n\033[1;32m      Welcome to KyroOS Carbon!         \033[0m\n\033[1;36m========================================\033[0m\n\n";
    install_buffer_to_fat(issue, strlen(issue), &g_dir_etc, "issue");

    const char *hname = "kyroos\n";
    install_buffer_to_fat(hname, strlen(hname), &g_dir_etc, "hostname");

    char passwd[192];
    snprintf(passwd, sizeof passwd,
             "root:x:0:0:root:/root:/bin/sh\n%s:x:1000:1000:Kyro User:/home/%s:/bin/sh\n",
             username, username);
    install_buffer_to_fat(passwd, strlen(passwd), &g_dir_etc, "passwd");

    install_buffer_to_fat(shadow, strlen(shadow), &g_dir_etc, "shadow");

    char group[128];
    snprintf(group, sizeof group, "root:x:0:\nusers:x:100:\nwheel:x:10:\n%s:x:1000:\n", username);
    install_buffer_to_fat(group, strlen(group), &g_dir_etc, "group");

    const char *resolv = "nameserver 8.8.8.8\nnameserver 1.1.1.1\n";
    install_buffer_to_fat(resolv, strlen(resolv), &g_dir_etc, "resolv.conf");

    const char *etc_files[] = {"os-version", "os-release", "issue", "hostname", "passwd", "shadow", "group", "resolv.conf", NULL};
    for (int i = 0; etc_files[i]; i++) {
        char path[64];
        int n = snprintf(path, sizeof path, "/etc/%s", etc_files[i]);
        if (n < 0 || n >= (int)sizeof path || add_module(path)) return -1;
    }

    install_buffer_to_fat(limine_conf_buf, (uint32_t)conf_len, &g_dir_limine, "limine.conf");
    install_buffer_to_fat(limine_conf_buf, (uint32_t)conf_len, &g_dir_root, "limine.conf");

    if (failed) return -1;
    for (size_t i = 0; i < DIR_COUNT; i++)
        if (finish_names(directories[i].dir)) return -1;
    printf("installer: staged %d binaries, FAT clusters used %u of %u\n",
           installed_count, g_next_cluster - 2, (g_part2_lba - g_data_lba) / CLUSTER_SECTORS);
    return 0;
}

int main(int argc, char *argv[]) {
    bool auto_yes = false, test_accounts=false;
    const char *requested = NULL, *username = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print("Usage: installer [--device /dev/sda] [--user NAME] [--yes] [--test-accounts]\n");
            print("KyroOS System Installation Wizard for partitioning, KyroFS formatting, and Limine setup.\n");
            print_flush();
            return 0;
        } else if (!strcmp(argv[i],"--user") && i+1 < argc && !username) {
            username = argv[++i];
        } else if (!strcmp(argv[i],"--test-accounts")) {
            test_accounts=true;
        } else if (strcmp(argv[i], "--yes") == 0 || strcmp(argv[i], "-y") == 0) {
            auto_yes = true;
        } else if (!strcmp(argv[i],"--device") && i+1 < argc && !requested) {
            requested = argv[++i];
        } else {
            print("installer: invalid option or missing argument\n");
            return 2;
        }
    }
    if (geteuid()) { print("installer: root required\n"); return 1; }

    if (!username) username = "kyro";
    if (!account_name_ok(username) || !strcmp(username,"root") ||
        !strcmp(username,"users") || !strcmp(username,"wheel")) {
        print("installer: invalid or reserved user name\n");
        return 1;
    }

    if (access(KR_MARKER,F_OK)==0 || access("/boot/kernel.elf",R_OK) ||
        access("/boot/limine/limine-bios.sys",R_OK)) {
        print("installer: refusing to repartition from an installed system. Boot the live ISO.\n");
        return 1;
    }
    print("\033[2J\033[H");
    print("\033[1;36m============================================================\033[0m\n");
    print("\033[1;32m         KyroOS System Installation Wizard v3.1            \033[0m\n");
    print("\033[1;36m============================================================\033[0m\n\n");
    print("Welcome! This installer will partition your drive, install\n");
    print("the native KyroFS filesystem, copy system binaries, and configure\n");
    print("the Limine multi-boot loader.\n\n");
    print_flush();

    // Recovery currently resolves the second partition of the primary IDE disk.
    const char *target_drive = "/dev/sda";
    if (requested && strcmp(requested,target_drive)) {
        print("installer: unsupported target, KyroFS recovery requires /dev/sda\n");
        return 1;
    }
    if (!requested && (!access("/dev/vda",F_OK) || !access("/dev/sdb",F_OK) || !access("/dev/hda",F_OK))) {
        print("installer: multiple disks detected, specify --device /dev/sda\n");
        return 1;
    }
    inst_disk_info_t dinfo = {0};
    int probe_fd = open(target_drive,O_RDONLY);
    int status = probe_fd < 0 ? -1 : ioctl(probe_fd,KR_INSTALL_INFO,&dinfo);
    if (probe_fd >= 0) close(probe_fd);
    if (status || dinfo.bytes_per_sector != SECTOR_SIZE) {
        print("installer: primary IDE disk unavailable, mounted or volatile\n");
        return 1;
    }
    uint64_t target_sectors = dinfo.total_sectors;

    // The primary IDE driver currently uses 28-bit LBA. Never wrap a write.
    if (target_sectors < 48*2048 || target_sectors > 8ull*1024*1024*2) {
        print("installer: unknown or unsupported size (48 MiB to 8 GiB)\n");
        return 1;
    }
    uint64_t size_mb = (target_sectors * SECTOR_SIZE) / (1024ULL * 1024ULL);

    print("Detected primary storage drive:\n");
    printf("  Device: \033[1;33m%s\033[0m (~%u MB, %u sectors)\n\n",
           target_drive, (uint32_t)size_mb, (uint32_t)target_sectors);

    if (!auto_yes) {
        printf("Do you want to install KyroOS to \033[1;33m%s\033[0m? [Y/n]: ", target_drive);
        print_flush();

        char ans[16];
        read_input(ans, sizeof(ans));
        if (ans[0] == 'n' || ans[0] == 'N') {
            print("Installation canceled by user.\n");
            print_flush();
            return 0;
        }

        printf("\n\033[1;31m[WARNING] All existing partitions on %s will be ERASED!\033[0m\n", target_drive);
        print("Are you sure you want to proceed? [yes/NO]: ");
        print_flush();

        read_input(ans, sizeof(ans));
        if (strcmp(ans, "yes") != 0 && strcmp(ans, "y") != 0 && strcmp(ans, "YES") != 0) {
            print("Aborted. No changes were made.\n");
            print_flush();
            return 0;
        }
    }

    char shadow[512], root_hash[CREDENTIAL_MAX]="", user_hash[CREDENTIAL_MAX]="";
    if (!test_accounts) {
        print("Set a password for root.\n");
        if (!account_prompt_new(root_hash)) return 1;
        printf("Set a password for %s (UID 1000).\n", username);
        if (!account_prompt_new(user_hash)) return 1;
    } else {
        print("WARNING: passwordless accounts for disposable tests only.\n");
    }
    snprintf(shadow,sizeof shadow,"root:%s:19000:0:99999:7:::\n%s:%s:19000:0:99999:7:::\n",
             root_hash, username, user_hash);

    uint32_t total_sectors = (uint32_t)target_sectors;
    g_part1_sectors = total_sectors > 160000 ? 131072 : 72000;
    g_part2_lba = g_part1_lba + g_part1_sectors;
    g_part2_sectors = total_sectors - g_part2_lba;
    uint64_t volume=0;
    int rng = open("/dev/urandom",O_RDONLY);
    int got = rng<0 ? -1 : read(rng,&volume,sizeof volume);
    if (rng>=0) close(rng);
    if (got!=sizeof volume || !volume) {
        print("installer: cannot generate a volume ID. Disk untouched.\n");
        return 1;
    }
    root_layout = kr_geometry(g_part2_sectors/8,volume);
    if (root_layout.bank_blocks < 2 || format_kyrofs_partition(-1, g_part2_lba, g_part2_sectors)) {
        print("installer: invalid KyroFS layout. Disk untouched.\n");
        return 1;
    }
    if (prepare_fat(shadow, username)) {
        print("installer: FAT preflight failed. Disk untouched.\n");
        return 1;
    }

    size_t stage2_size = sizeof(binary_limine_hdd_bin_data) - 512;
    uint32_t stage2_sectors = (uint32_t)((stage2_size + 511) / 512);
    if (!stage2_size || stage2_sectors >= g_part1_lba) {
        print("installer: Limine stage 2 does not fit. Disk untouched.\n");
        return 1;
    }
    uint8_t *stage2_buf = (uint8_t *)calloc(stage2_sectors, 512);
    if (!stage2_buf) {
        printf("\033[1;31mError: Out of memory allocating stage2 buffer!\033[0m\n");
        return 1;
    }
    memcpy(stage2_buf, &binary_limine_hdd_bin_data[512], stage2_size);

    g_dfd = open(target_drive, O_RDWR);
    inst_disk_info_t current = {0};
    if (g_dfd < 0 || ioctl(g_dfd, KR_INSTALL_INFO, &current) ||
        current.bytes_per_sector != SECTOR_SIZE || current.total_sectors != target_sectors) {
        if (g_dfd >= 0) close(g_dfd);
        print("installer: target unavailable or changed. Disk untouched.\n");
        return 1;
    }

    print("\n\033[1;34m[1/5]\033[0m Writing Master Boot Record (MBR) and Partition Table...\n");
    print_flush();

    // 1. Write Limine Stage 1 MBR to Sector 0
    uint8_t mbr_sec[SECTOR_SIZE];
    memset(mbr_sec, 0, sizeof(mbr_sec));
    memcpy(mbr_sec, binary_limine_hdd_bin_data, 512);

    // Hardcode Stage 2 byte location at 0x1A4 (512 = LBA 1)
    uint64_t stage2_loc = 512;
    memcpy(mbr_sec + 0x1A4, &stage2_loc, sizeof(uint64_t));

    // Set non-zero MBR disk ID
    mbr_sec[0x1B8] = 0x4B; mbr_sec[0x1B9] = 0x59; mbr_sec[0x1BA] = 0x52; mbr_sec[0x1BB] = 0x4F;

    // Partition 1: Boot Partition (Active Bootable, Type 0x0C FAT32 LBA)
    mbr_partition_t *part1 = (mbr_partition_t *)(mbr_sec + 446);
    part1->boot_indicator = 0x80; // Active bootable
    lba_to_chs(g_part1_lba, &part1->start_head, &part1->start_sector, &part1->start_cylinder);
    part1->partition_type = 0x0C; // FAT32 LBA Boot partition
    lba_to_chs(g_part1_lba + g_part1_sectors - 1, &part1->end_head, &part1->end_sector, &part1->end_cylinder);
    part1->start_lba = g_part1_lba;
    part1->sector_count = g_part1_sectors;

    // Partition 2: KyroFS System Partition (Type 0x83 = Linux / KyroFS native)
    mbr_partition_t *part2 = (mbr_partition_t *)(mbr_sec + 446 + 16);
    part2->boot_indicator = 0x00;
    lba_to_chs(g_part2_lba, &part2->start_head, &part2->start_sector, &part2->start_cylinder);
    part2->partition_type = 0x83; // Linux / KyroFS Native
    lba_to_chs(g_part2_lba + g_part2_sectors - 1, &part2->end_head, &part2->end_sector, &part2->end_cylinder);
    part2->start_lba = g_part2_lba;
    part2->sector_count = g_part2_sectors;

    // Standard MBR Boot Signature
    mbr_sec[510] = 0x55;
    mbr_sec[511] = 0xAA;

    if (write_exact_at(g_dfd, 0, mbr_sec, SECTOR_SIZE) != 0) {
        print("\033[1;31mError: Failed to write MBR to disk!\033[0m\n");
        close(g_dfd);
        return 1;
    }

    // 2. Write Limine Stage 2 into post-MBR gap (Sectors 1..44)
    if (write_exact_at(g_dfd, 512, stage2_buf, stage2_sectors * 512) != 0) {
    bool verified = lseek(g_dfd, 0, SEEK_SET) == 0 &&
                    read(g_dfd, g_io_chunk, SECTOR_SIZE) == SECTOR_SIZE &&
                    !memcmp(g_io_chunk, mbr_sec, SECTOR_SIZE);
    for (size_t off = 0; verified && off < stage2_sectors * SECTOR_SIZE; ) {
        size_t bytes = stage2_sectors * SECTOR_SIZE - off;
        if (bytes > sizeof g_io_chunk) bytes = sizeof g_io_chunk;
        verified = read(g_dfd, g_io_chunk, bytes) == (int)bytes &&
                   !memcmp(g_io_chunk, stage2_buf + off, bytes);
        off += bytes;
    }
    if (!verified) {
        free(stage2_buf);
        print("\033[1;31mError: Failed to write Limine Stage 2!\033[0m\n");
        close(g_dfd);
        return 1;
    }

    // Verify MBR and Stage 2 readback
        free(stage2_buf);
        print("\033[1;31mError: MBR / Stage 2 verification readback failed!\033[0m\n");
        close(g_dfd);
        return 1;
    }
    free(stage2_buf);

    print("\033[1;32m      Limine MBR Stage 1 and Stage 2 written and verified.\033[0m\n");
    printf("\033[1;32m      Partition 1 (/dev/sda1): Bootloader ESP/BIOS (%u MB)\033[0m\n",
           (uint32_t)(g_part1_sectors / 2048));
    printf("\033[1;32m      Partition 2 (/dev/sda2): KyroFS System Partition (~%u MB, Type 0x83)\033[0m\n",
           (uint32_t)(g_part2_sectors / 2048));
    print_flush();

    // ------------------------------------------------------------------------
    // Step 2: Format Partition 2 with native KyroFS (KYROFS02)
    // ------------------------------------------------------------------------
    print("\033[1;34m[2/5]\033[0m Formatting KyroFS filesystem on /dev/sda2...\n");
    print_flush();

    if (format_kyrofs_partition(g_dfd, g_part2_lba, g_part2_sectors) == 0 && !failed) {
        print("\033[1;32m      KyroFS filesystem (v3) formatted successfully.\033[0m\n");
    } else {
        goto install_failed;
    }
    print_flush();

    // ------------------------------------------------------------------------
    // Step 3: Setup FAT32 Bootloader Partition and Directory Hierarchy
    // ------------------------------------------------------------------------
    print("\033[1;34m[3/5]\033[0m Formatting FAT32 boot partition and directory hierarchy...\n");
    print_flush();

    // Boot partition BPB (512-byte clusters -> >= 65525 clusters -> valid FAT32)
    uint8_t vbr[SECTOR_SIZE];
    memset(vbr, 0, sizeof(vbr));
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    memcpy(vbr + 3, "MSWIN4.1", 8);
    *(uint16_t *)(vbr + 11) = SECTOR_SIZE;
    vbr[13] = CLUSTER_SECTORS;
    *(uint16_t *)(vbr + 14) = RESERVED_SECTORS;
    vbr[16] = 2;
    vbr[21] = 0xF8;
    *(uint16_t *)(vbr + 24) = 63;
    *(uint16_t *)(vbr + 26) = 255;
    *(uint32_t *)(vbr + 28) = g_part1_lba;
    *(uint32_t *)(vbr + 32) = g_part1_sectors;
    *(uint32_t *)(vbr + 36) = g_sectors_per_fat;
    *(uint32_t *)(vbr + 44) = 2; // Root cluster
    *(uint16_t *)(vbr + 48) = 1; // FSInfo
    *(uint16_t *)(vbr + 50) = 6; // Backup boot
    vbr[64] = 0x80;
    vbr[66] = 0x29;
    *(uint32_t *)(vbr + 67) = 0x4B59524F;
    memcpy(vbr + 71, FAT_LABEL, 11);
    memcpy(vbr + 82, "FAT32   ", 8);
    vbr[510] = 0x55; vbr[511] = 0xAA;

    write_exact_at(g_dfd, (int64_t)g_part1_lba * SECTOR_SIZE, vbr, SECTOR_SIZE);
    write_exact_at(g_dfd, (int64_t)(g_part1_lba + 6) * SECTOR_SIZE, vbr, SECTOR_SIZE);

    uint8_t fsinfo[SECTOR_SIZE];
    memset(fsinfo, 0, sizeof(fsinfo));
    *(uint32_t *)(fsinfo + 0) = 0x41615252;
    *(uint32_t *)(fsinfo + 484) = 0x61417272;
    uint32_t free_clusters = (g_part2_lba - g_data_lba) / CLUSTER_SECTORS - (g_next_cluster - 2);
    *(uint32_t *)(fsinfo + 488) = free_clusters;
    *(uint32_t *)(fsinfo + 492) = free_clusters ? g_next_cluster : 0xFFFFFFFF;
    *(uint32_t *)(fsinfo + 508) = 0xAA550000;
    write_exact_at(g_dfd, (int64_t)(g_part1_lba + 1) * SECTOR_SIZE, fsinfo, SECTOR_SIZE);
    write_exact_at(g_dfd, (int64_t)(g_part1_lba + 7) * SECTOR_SIZE, fsinfo, SECTOR_SIZE);
    if (failed) goto install_failed;

    print("\033[1;34m[4/5]\033[0m Installing kernel, Limine stage files, and system binaries...\n");
    print_flush();

    for (fat_file_t *f = files; f; f = f->next) {
        uint32_t lba = g_data_lba + (f->start - 2) * CLUSTER_SECTORS;
        if (write_exact_at(g_dfd, (int64_t)lba * SECTOR_SIZE, f->data, f->bytes)) goto install_failed;
    }
    print("\033[1;32m      System files and limine.conf written.\033[0m\n");
    print_flush();

    // ------------------------------------------------------------------------
    // Step 5: Finalizing directories and FAT32 tables
    // ------------------------------------------------------------------------
    print("\033[1;34m[5/5]\033[0m Flushing FAT32 directories and allocation tables...\n");
    print_flush();

    for (size_t i = 0; i < DIR_COUNT; i++) flush_fat_dir(directories[i].dir);

    write_exact_at(g_dfd, (int64_t)g_fat1_lba * SECTOR_SIZE, g_fat_table, sizeof(g_fat_table));
    write_exact_at(g_dfd, (int64_t)g_fat2_lba * SECTOR_SIZE, g_fat_table, sizeof(g_fat_table));

    if (failed) goto install_failed;
    close(g_dfd);

    print("\n\033[1;32m============================================================\033[0m\n");
    print("\033[1;32m   CONGRATULATIONS! KyroOS has been installed successfully! \033[0m\n");
    print("\033[1;32m============================================================\033[0m\n\n");
    print("You can now reboot your machine and boot directly from your drive:\n");
    print("  1. Remove the ISO installation media.\n");
    printf("  2. Select '%s' as the primary boot device.\n\n", target_drive);
    print_flush();

    return 0;

install_failed:
    close(g_dfd);
    print("installer: incomplete installation, check disk writes, capacity and source files\n");
    print_flush();
    return 1;
}
