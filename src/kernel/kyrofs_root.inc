/*
 * Installed-root checkpoints. This is part of kyrofs.c, sharing its private
 * directory and file structures. Immutable Limine files are represented by
 * their paths. A complete namespace preserves deletions across cold boots.
 */
#include "kyro_root.h"

typedef struct {
    uint32_t uid, gid, size;
    uint16_t mode;
    uint8_t name_bytes, kind;
} kr_record;

enum { KR_DIR=1, KR_BOOT_FILE, KR_DATA };
static kr_layout layout;
static vfs_node_t *partition;
int kyrofs_has_disk_root(void) { return partition != NULL; }
static uint64_t generation;
static int active_bank;
static uint8_t *snapshot;
static size_t snapshot_capacity;

static uint64_t bank_offset(int bank) {
    return ((uint64_t)layout.first_block + bank*layout.bank_blocks)*KYROFS_BLOCK_SIZE;
}

static bool transient(vfs_node_t *n) {
    return n && (!strcmp(n->name,"dev") || !strcmp(n->name,"proc") || !strcmp(n->name,"tmp"));
}

static bool persistent(vfs_node_t *node) {
    if (!partition || !node || (node->write!=kyrofs_write && node->finddir!=kyrofs_finddir))
        return false;
    kyrofs_ino_dirent_t *entry = (void *)node;
    if (entry->unlinked) return false;
    while (entry->parent && entry->parent!=vfs_root) entry=(void *)entry->parent;
    return !transient(&entry->node);
}

static bool reserve_snapshot(size_t n) {
    if (n<=snapshot_capacity) return true;
    if (n > layout.bank_blocks*KYROFS_BLOCK_SIZE-KR_SECTOR) return false;
    size_t cap = (n+4095)&~(size_t)4095;
    void *p=kmalloc(cap);
    if (!p) return false;
    if (snapshot) {
        memcpy(p,snapshot,snapshot_capacity);
        kfree(snapshot);
    }
    snapshot=p;
    snapshot_capacity=cap;
    return true;
}

static kyrofs_ino_dirent_t *next_entry(kyrofs_ino_dirent_t *e) {
    if (e->node.flags==VFS_DIRECTORY && e->node.ptr &&
        !(e->parent==vfs_root && transient(&e->node))) return e->node.ptr;
    while (e && !e->next) e=(void *)e->parent;
    return e ? e->next : NULL;
}

static int checkpoint(vfs_node_t *changed) {
    if (!persistent(changed)) return 0;
    size_t used=0, limit=layout.bank_blocks*KYROFS_BLOCK_SIZE-KR_SECTOR;
    for (kyrofs_ino_dirent_t *e=root_node;e;e=next_entry(e)) {
        vfs_node_t *n=&e->node;
        if (e->parent==vfs_root && transient(n)) continue;
        char path[MAX_FILENAME_LEN];
        unsigned start=sizeof(path);
        for (kyrofs_ino_dirent_t *p=e;p->parent;p=(void *)p->parent) {
            unsigned len=strlen(p->node.name);
            if (start<=len+1) return -ENAMETOOLONG;
            start-=len;
            memcpy(path+start,p->node.name,len);
            path[--start]='/';
        }
        if (e==root_node) path[--start]='/';
        unsigned kind=n->flags==VFS_DIRECTORY ? KR_DIR : e->boot_file ? KR_BOOT_FILE : KR_DATA;
        kr_record rec={n->uid,n->gid,kind==KR_DATA ? n->length : 0,n->mode,
                       sizeof(path)-start,kind};
        size_t bytes=sizeof(rec)+rec.name_bytes+(size_t)rec.size;
        if (bytes>limit-used) return -ENOSPC;
        if (!reserve_snapshot(used+bytes)) return -ENOMEM;
        memcpy(snapshot+used,&rec,sizeof(rec));
        used+=sizeof(rec);
        memcpy(snapshot+used,path+start,rec.name_bytes);
        used+=rec.name_bytes;
        if (rec.size) {
            kyrofs_file_content_t *file=n->ptr;
            memcpy(snapshot+used,file->content,rec.size);
            used+=rec.size;
        }
    }
    kr_header h={.magic=KR_MAGIC,.volume=layout.volume,.generation=generation+1,
                 .bytes=used,.checksum=kr_crc(snapshot,used)};
    h.header_crc=kr_crc(&h,sizeof(h));
    uint64_t offset=bank_offset(1-active_bank);
    // Each partition write includes an ATA cache flush. Commit last. A torn
    // payload cannot invalidate the active bank or pass its own checksum.
    if (partition->write(partition,offset+sizeof(h),used,snapshot)!=used ||
        partition->write(partition,offset,sizeof(h),(uint8_t *)&h)!=sizeof(h)) return -EIO;
    active_bank=1-active_bank;
    generation=h.generation;
    return 0;
}

int kyrofs_setattr(vfs_node_t *n, uint32_t uid, uint32_t gid, uint16_t mode) {
    uint32_t old_uid=n->uid, old_gid=n->gid;
    uint16_t old_mode=n->mode;
    n->uid=uid; n->gid=gid; n->mode=mode;
    int rc=checkpoint(n);
    if (rc) { n->uid=old_uid; n->gid=old_gid; n->mode=old_mode; }
    return rc;
}

static int read_bank(int bank, kr_header *h) {
    if (partition->read(partition,bank_offset(bank),sizeof(*h),(uint8_t *)h)!=sizeof(*h))
        return -EIO;
    uint32_t crc=h->header_crc;
    h->header_crc=0;
    if (h->magic!=KR_MAGIC || h->volume!=layout.volume || !h->generation ||
        h->bytes>layout.bank_blocks*KYROFS_BLOCK_SIZE-KR_SECTOR ||
        crc!=kr_crc(h,sizeof(*h))) h->generation=0;
    return 0;
}

static bool restore_tree(size_t size) {
    // All checksums have been checked before any namespace mutation. Rebuild
    // the mutable tree alongside the boot modules, then move the live mounts.
    kyrofs_ino_dirent_t *old=root_node;
    kyrofs_ino_dirent_t *fresh=kmalloc(sizeof(*fresh));
    if (!fresh) return false;
    *fresh=*old;
    fresh->node.ptr=NULL;
    size_t at=0;
    while (at<size) {
        kr_record rec;
        if (size-at<sizeof(rec)) return false;
        memcpy(&rec,snapshot+at,sizeof(rec));
        at+=sizeof(rec);
        if (!rec.name_bytes || rec.name_bytes>size-at || rec.kind<KR_DIR ||
            rec.kind>KR_DATA || (rec.kind!=KR_DATA && rec.size)) return false;
        char path[MAX_FILENAME_LEN];
        memcpy(path,snapshot+at,rec.name_bytes);
        path[rec.name_bytes]=0;
        at+=rec.name_bytes;
        if (path[0]!='/' || strlen(path)!=rec.name_bytes || rec.size>size-at ||
            (rec.mode & ~01777u)) return false;
        vfs_node_t *n=&fresh->node;
        if (!strcmp(path,"/")) {
            if (at!=sizeof(rec)+1 || rec.kind!=KR_DIR) return false;
        } else {
            if (strstr(path,"//") || strstr(path,"/../") || strstr(path,"/./")) return false;
            vfs_node_t *base=rec.kind==KR_BOOT_FILE ? vfs_resolve_path(&old->node,path) : NULL;
            char *name=strrchr(path,'/');
            *name++=0;
            if (!*name || !strcmp(name,".") || !strcmp(name,"..")) return false;
            vfs_node_t *parent=path[0] ? vfs_resolve_path(&fresh->node,path+1) : &fresh->node;
            if (!parent || !(parent->flags & VFS_DIRECTORY) || vfs_finddir(parent,name) ||
                kyrofs_create_node(parent,name,rec.kind==KR_DIR ? VFS_DIRECTORY : VFS_FILE)) return false;
            n=vfs_finddir(parent,name);
            if (!n || (parent==&fresh->node && transient(n))) return false;
            if (rec.kind==KR_BOOT_FILE) {
                if (!base || base->write!=kyrofs_write) return false;
                // Swap in the immutable file storage without a second copy.
                void *tmp=n->ptr; n->ptr=base->ptr; base->ptr=tmp;
                n->length=base->length;
                ((kyrofs_ino_dirent_t *)n)->boot_file=true;
            } else if (rec.size && kyrofs_write(n,0,rec.size,snapshot+at)!=rec.size) return false;
        }
        n->uid=rec.uid; n->gid=rec.gid; n->mode=rec.mode;
        at+=rec.size;
    }
    // Iterative postorder release keeps deep directory trees off the kernel stack.
    kyrofs_ino_dirent_t *p=old;
    while (p) {
        if (p->node.flags==VFS_DIRECTORY && p->node.ptr) {
            kyrofs_ino_dirent_t *child=p->node.ptr;
            p->node.ptr=child->next;
            if (p==old && transient(&child->node)) {
                child->parent=&fresh->node;
                child->next=fresh->node.ptr;
                fresh->node.ptr=child;
            } else p=child;
        } else {
            kyrofs_ino_dirent_t *parent=(void *)p->parent;
            p->unlinked=true;
            release_unlinked(p);
            p=parent;
        }
    }
    root_node=fresh;
    vfs_root=&root_node->node;
    return true;
}

int kyrofs_restore_root(void) {
    vfs_node_t *marker=vfs_resolve_path(vfs_root,KR_MARKER);
    if (!marker) return 0; // Live ISO or pre-v3 installation.
    vfs_node_t *disk=vfs_resolve_path(vfs_root,"/dev/sda");
    vfs_node_t *part=vfs_resolve_path(vfs_root,"/dev/sda2");
    MBR mbr;
    ide_disk_info_t info;
    if (!disk || !part || !part->read || !part->write || !disk->ioctl ||
        marker->length!=sizeof(layout) || kyrofs_read(marker,0,sizeof(layout),(void *)&layout)!=sizeof(layout) ||
        disk->ioctl(disk,IDE_IOCTL_GET_DISK_INFO,&info) ||
        disk->read(disk,0,sizeof(mbr),(void *)&mbr)!=sizeof(mbr)) return -ENODEV;
    MBR_PartitionEntry one=mbr.partitions[0], two=mbr.partitions[1];
    uint64_t end=(uint64_t)two.lba_first_sector+two.sector_count;
    if (mbr.boot_signature!=0xaa55 || one.type!=0x0c || two.type!=0x83 ||
        one.lba_first_sector!=2048 || (uint64_t)one.lba_first_sector+one.sector_count!=two.lba_first_sector ||
        end>info.total_sectors || end>(1ull<<28) || info.bytes_per_sector!=512) return -EINVAL;
    kr_layout expected=kr_geometry(two.sector_count/8,layout.volume);
    kyrofs_superblock_t sb;
    if (!layout.volume || memcmp(&layout,&expected,sizeof(layout)) || layout.first_block<512 ||
        part->read(part,0,sizeof(sb),(void *)&sb)!=sizeof(sb)) return -EINVAL;
    unsigned crc=sb.crc32;
    sb.crc32=0;
    if (sb.magic!=KYROFS_MAGIC || sb.version!=3 || sb.block_size!=KYROFS_BLOCK_SIZE ||
        sb.total_blocks!=layout.first_block || memcmp(sb.reserved,&layout,sizeof(layout)) ||
        kr_crc(&sb,sizeof(sb))!=crc) return -EINVAL;
    partition=part;
    kr_header h[2];
    if (read_bank(0,h) || read_bank(1,h+1)) return -EIO;
    for (int attempt=0;attempt<2;attempt++) {
        int i=h[1].generation>h[0].generation;
        if (!h[i].generation) break;
        unsigned n=h[i].bytes;
        if (!reserve_snapshot(n)) return -ENOMEM;
        if (n && part->read(part,bank_offset(i)+KR_SECTOR,n,snapshot)!=n) return -EIO;
        if (kr_crc(snapshot,n)!=h[i].checksum) {
            h[i].generation=0;
            klog(LOG_WARN,"KyroFS: incomplete checkpoint, trying previous bank");
            continue;
        }
        partition=NULL; // Suppress writes during recovery.
        if (n ? !restore_tree(n) : h[i].generation!=1) return -EINVAL;
        generation=h[i].generation;
        active_bank=i;
        partition=part;
        klog(LOG_INFO,"KyroFS: persistent root ready, generation %llu",(unsigned long long)generation);
        return 0;
    }
    return -EIO;
}
