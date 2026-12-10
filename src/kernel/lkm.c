#include "lkm.h"
#include "pci.h"
#include "elf.h"
#include "log.h"
#include "heap.h"
#include "kstring.h"
#include "pmm.h"
#include "vmm.h"
#include "devfs.h"
#include "isr.h"
#include "scheduler.h"
#include "uaccess.h"
#include "errno.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Global LKM manager instance
lkm_manager_t g_lkm_manager;

// Forward declarations for kernel functions
extern void vfs_close(vfs_node_t *node);

// Kernel symbol table for module relocations
typedef struct {
    const char *name;
    uint64_t address;
} kernel_symbol_t;

// List of exported kernel symbols
static kernel_symbol_t kernel_symbols[] = {
    {"pci_visit_devices", (uint64_t)pci_visit_devices},
    {"pci_config_read_dword", (uint64_t)pci_config_read_dword},
    {"pci_config_write_dword", (uint64_t)pci_config_write_dword},
    {"pci_config_read_word", (uint64_t)pci_config_read_word},
    {"pci_config_write_word", (uint64_t)pci_config_write_word},
    // Logging & Printing
    {"klog", (uint64_t)klog},
    {"klog_print_str", (uint64_t)klog_print_str},
    {"klog_putchar", (uint64_t)klog_putchar},
    {"ksprintf", (uint64_t)ksprintf},

    // Memory
    {"kmalloc", (uint64_t)kmalloc},
    {"kfree", (uint64_t)kfree},
    {"pmm_alloc_page", (uint64_t)pmm_alloc_page},
    {"pmm_free_page", (uint64_t)pmm_free_page},
    {"vmm_map_page", (uint64_t)vmm_map_page},
    {"vmm_unmap_page", (uint64_t)vmm_unmap_page},

    // String & Memory operations
    {"memcpy", (uint64_t)memcpy},
    {"memset", (uint64_t)memset},
    {"strlen", (uint64_t)strlen},
    {"strcmp", (uint64_t)strcmp},
    {"strncmp", (uint64_t)strncmp},
    {"strcpy", (uint64_t)strcpy},
    {"strncpy", (uint64_t)strncpy},

    // VFS & DevFS
    {"vfs_read", (uint64_t)vfs_read},
    {"vfs_write", (uint64_t)vfs_write},
    {"vfs_finddir", (uint64_t)vfs_finddir},
    {"vfs_resolve_path", (uint64_t)vfs_resolve_path},
    {"devfs_register_device", (uint64_t)devfs_register_device},

    // Scheduler & Timer
    {"schedule", (uint64_t)schedule},
    {"thread_create", (uint64_t)thread_create},
    {"timer_get_ticks", (uint64_t)timer_get_ticks},

    // Interrupts
    {"disable_interrupts", (uint64_t)disable_interrupts},
    {"enable_interrupts", (uint64_t)enable_interrupts},

    {NULL, 0} // Sentinel
};

static uint64_t find_kernel_symbol(const char *name) {
    for (int i = 0; kernel_symbols[i].name != NULL; i++) {
        if (strcmp(kernel_symbols[i].name, name) == 0) {
            return kernel_symbols[i].address;
        }
    }
    return 0;
}

// Module init and exit may sleep. Never spin or disable interrupts while
// waiting for a competing operation, including a recursive load from init.
static bool enter_manager(lkm_manager_t *mgr) {
    return !__atomic_test_and_set(&mgr->busy,__ATOMIC_ACQUIRE);
}

static void leave_manager(lkm_manager_t *mgr) {
    __atomic_clear(&mgr->busy,__ATOMIC_RELEASE);
}

// DevFS interface for /dev/lkm
static uint32_t lkm_dev_read(vfs_node_t *node, uint64_t offset, uint32_t size, uint8_t *buffer) {
    (void)node;
    char text[1024];
    int len = 0;
    if (!enter_manager(&g_lkm_manager)) return 0;
    kernel_module_t *mod = g_lkm_manager.modules;
    len += ksprintf(text + len, "MODULE               SIZE     ABI     REFS\n");
    len += ksprintf(text + len, "-----------------------------------------------------\n");
    if (!mod) {
        len += ksprintf(text + len, "(no modules loaded)\n");
    } else {
        while (mod) {
            char line[256];
            int n = ksprintf(line, "%s  %u bytes  abi:%u  refs:%d\n",
                             mod->name, (uint32_t)mod->size, LKM_ABI_VERSION, mod->refcount);
            if (n <= 0 || len + n >= (int)sizeof(text)) break;
            memcpy(text + len, line, (size_t)n);
            len += n;
            text[len] = '\0';
            mod = mod->next;
        }
    }
    leave_manager(&g_lkm_manager);
    if (offset >= (uint64_t)len) return 0;
    uint32_t avail = len - offset;
    if (size > avail) size = avail;
    memcpy(buffer, text + offset, size);
    return size;
}

static uint32_t lkm_dev_write(vfs_node_t *node, uint64_t offset, uint32_t size, uint8_t *buffer) {
    (void)node; (void)offset;
    char cmd[MAX_FILENAME_LEN];
    thread_t *t = get_current_thread();
    if (!t || t->euid || !size || size >= sizeof(cmd)) return 0;
    memcpy(cmd, buffer, size);
    cmd[size] = 0;
    if (cmd[size-1] == '\n') cmd[size-1] = 0;
    int rc = cmd[0] == '-' ? lkm_unload_module(&g_lkm_manager, cmd + 1)
                           : lkm_load_module(&g_lkm_manager, cmd);
    return rc == 0 ? size : 0;
}

static int lkm_dev_ioctl(vfs_node_t *node, int request, void *argp) {
    (void)node;
    thread_t *t = get_current_thread();
    if (!t || t->euid != 0) return -EPERM;
    if (!argp) return -EINVAL;
    char buf[MAX_FILENAME_LEN];
    int rc = copy_user_string(buf, (const char *)argp, sizeof(buf));
    if (rc != 0) return rc;
    if (request == 1) { // Load path
        return lkm_load_module(&g_lkm_manager, buf);
    } else if (request == 2) { // Unload name
        return lkm_unload_module(&g_lkm_manager, buf);
    }
    return -EINVAL;
}

void lkm_manager_init(lkm_manager_t *mgr) {
    mgr->modules = NULL;
    mgr->module_count = 0;
    mgr->busy = 0;

    // Register /dev/lkm node for userspace inspection and control
    vfs_node_t *dev = kmalloc(sizeof(vfs_node_t));
    if (dev) {
        memset(dev, 0, sizeof(vfs_node_t));
        strncpy(dev->name, "lkm", MAX_FILENAME_LEN - 1);
        dev->flags = VFS_CHARDEVICE;
        dev->mode = 0644;
        dev->read = lkm_dev_read;
        dev->write = lkm_dev_write;
        dev->ioctl = lkm_dev_ioctl;
        devfs_register_device("lkm", dev);
    }

    klog(LOG_INFO, "LKM: Module manager initialized, /dev/lkm registered.");
}

static kernel_module_t *lkm_find_module(lkm_manager_t *mgr, const char *name) {
    kernel_module_t *mod = mgr->modules;
    while (mod) {
        if (strcmp(mod->name, name) == 0) {
            return mod;
        }
        mod = mod->next;
    }
    return NULL;
}

// All non-NOBITS sections must already have been bounds checked.
static int check_metadata(lkm_manager_t *mgr, const uint8_t *data, const Elf64_Ehdr *eh,
                          const Elf64_Shdr *sections, kernel_module_t **providers,
                          unsigned *provider_count) {
    if (eh->e_shstrndx >= eh->e_shnum) return -ENOEXEC;
    const Elf64_Shdr *names = &sections[eh->e_shstrndx];
    if (names->sh_type != SHT_STRTAB || !names->sh_size ||
        data[names->sh_offset+names->sh_size-1]) return -ENOEXEC;
    const char *strings = (const char *)(data+names->sh_offset);
    const Elf64_Shdr *abi = NULL, *requires = NULL;

    for (unsigned i=0; i<eh->e_shnum; i++) {
        const Elf64_Shdr *s = &sections[i];
        if (s->sh_name >= names->sh_size) return -ENOEXEC;
        const char *name = strings + s->sh_name;
        if (!strcmp(name,".kyro.abi")) {
            if (abi || s->sh_type != SHT_PROGBITS || s->sh_flags != SHF_ALLOC ||
                s->sh_size != sizeof(lkm_abi_t)) return -ENOEXEC;
            abi = s;
        } else if (!strcmp(name,".kyro.requires")) {
            if (requires || s->sh_type != SHT_PROGBITS || s->sh_flags != SHF_ALLOC ||
                !s->sh_size || s->sh_size % sizeof(lkm_name_t) ||
                s->sh_size > LKM_MAX_REQUIRES*sizeof(lkm_name_t)) return -ENOEXEC;
            requires = s;
        }
    }
    if (!abi) {
        klog(LOG_ERROR,"LKM: missing .kyro.abi, rebuild with the current lkm.h");
        return -ENOEXEC;
    }
    lkm_abi_t tag;
    memcpy(&tag,data+abi->sh_offset,sizeof(tag));
    if (tag.magic != LKM_ABI_MAGIC || tag.version != LKM_ABI_VERSION) {
        klog(LOG_ERROR,"LKM: incompatible module ABI %u, expected %u",tag.version,LKM_ABI_VERSION);
        return -ENOEXEC;
    }
    if (!requires) return 0;
    const lkm_name_t *ids = (const lkm_name_t *)(data+requires->sh_offset);
    unsigned count = requires->sh_size/sizeof(lkm_name_t);
    for (unsigned i=0; i<count; i++) {
        if (!ids[i][0] || ids[i][sizeof(lkm_name_t)-1]) return -ENOEXEC;
        kernel_module_t *provider = lkm_find_module(mgr,ids[i]);
        if (!provider) {
            klog(LOG_ERROR,"LKM: required module '%s' is not loaded",ids[i]);
            return -ENOENT;
        }
        for (unsigned j=0; j<i; j++) if (provider == providers[j]) return -ENOEXEC;
        providers[i] = provider;
    }
    *provider_count = count;
    return 0;
}

static void release_providers(kernel_module_t *mod) {
    while (mod->provider_count) mod->providers[--mod->provider_count]->refcount--;
}

static int lkm_load_from_buffer(lkm_manager_t *mgr, const uint8_t *data, size_t size,
                                kernel_module_t **out_module) {
    klog(LOG_INFO, "LKM: Loading module from buffer (%u bytes).", size);

    if (size < sizeof(Elf64_Ehdr)) {
        klog(LOG_ERROR, "LKM: Module too small.");
        return -1;
    }

    const Elf64_Ehdr *ehdr = (const Elf64_Ehdr *)data;

    // Verify ELF header
    if (ehdr->e_ident[EI_MAG0] != ELFMAG0 || ehdr->e_ident[EI_MAG1] != ELFMAG1 ||
        ehdr->e_ident[EI_MAG2] != ELFMAG2 || ehdr->e_ident[EI_MAG3] != ELFMAG3) {
        klog(LOG_ERROR, "LKM: Invalid ELF magic.");
        return -1;
    }

    if (ehdr->e_ident[EI_CLASS] != ELFCLASS64) {
        klog(LOG_ERROR, "LKM: Not a 64-bit ELF.");
        return -1;
    }

    if (ehdr->e_machine != 62 || ehdr->e_ident[5] != 1 || ehdr->e_type != ET_REL) {
        klog(LOG_ERROR, "LKM: Not a relocatable ELF (ET_REL).");
        return -1;
    }

    if (ehdr->e_shnum == 0 || ehdr->e_shentsize != sizeof(Elf64_Shdr) ||
        ehdr->e_shoff > size ||
        (uint64_t)ehdr->e_shnum > (size - ehdr->e_shoff) / sizeof(Elf64_Shdr)) {
        klog(LOG_ERROR, "LKM: Invalid section header table bounds.");
        return -1;
    }

    const Elf64_Shdr *shdr = (const Elf64_Shdr *)(data + ehdr->e_shoff);

    for (int i = 0; i < ehdr->e_shnum; i++) {
        if (shdr[i].sh_type != SHT_NOBITS) {
            if (shdr[i].sh_offset > size || shdr[i].sh_size > size - shdr[i].sh_offset) {
                klog(LOG_ERROR, "LKM: Section %d exceeds module buffer.", i);
                return -1;
            }
        }
    }

    kernel_module_t *providers[LKM_MAX_REQUIRES];
    unsigned provider_count = 0;
    int rc = check_metadata(mgr,data,ehdr,shdr,providers,&provider_count);
    if (rc) return rc;

    // Track loaded addresses for each section
    uint64_t *section_addrs = kmalloc(ehdr->e_shnum * sizeof(uint64_t));
    if (!section_addrs) {
        klog(LOG_ERROR, "LKM: Failed to allocate section table.");
        return -1;
    }
    memset(section_addrs, 0, ehdr->e_shnum * sizeof(uint64_t));

    // Calculate total size for SHF_ALLOC sections
    size_t total_size = 0;
    for (int i = 0; i < ehdr->e_shnum; i++) {
        if (shdr[i].sh_flags & 0x2 /* SHF_ALLOC */) {
            size_t align = shdr[i].sh_addralign ? shdr[i].sh_addralign : 1;
            if (align > 4096 || (align & (align-1))) {
                kfree(section_addrs);
                return -1;
            }
            total_size = (total_size + align - 1) & ~(align - 1);
            if (shdr[i].sh_size > 64u*1024*1024 - total_size) {
                kfree(section_addrs);
                return -E2BIG;
            }
            total_size += shdr[i].sh_size;
        }
    }
    if (total_size == 0) total_size = 0x1000;

    size_t plt_offset = (total_size + 15) & ~15;
    total_size = plt_offset + 0x1000; // Extra page for PLT trampolines

    // Allocate memory
    uint8_t *module_base = (uint8_t *)kmalloc(total_size + 0x1000);
    if (!module_base) {
        kfree(section_addrs);
        klog(LOG_ERROR, "LKM: Failed to allocate memory for module.");
        return -1;
    }

    uint8_t *aligned_base = (uint8_t *)(((uint64_t)module_base + 0xFFF) & ~0xFFF);
    memset(aligned_base, 0, total_size);

    // Lay out sections
    size_t current_offset = 0;
    for (int i = 0; i < ehdr->e_shnum; i++) {
        if (shdr[i].sh_flags & 0x2 /* SHF_ALLOC */) {
            size_t align = shdr[i].sh_addralign ? shdr[i].sh_addralign : 1;
            current_offset = (current_offset + align - 1) & ~(align - 1);
            section_addrs[i] = (uint64_t)(aligned_base + current_offset);
            if (shdr[i].sh_type != SHT_NOBITS) {
                memcpy(aligned_base + current_offset, data + shdr[i].sh_offset, shdr[i].sh_size);
            }
            current_offset += shdr[i].sh_size;
        }
    }

    #define MAX_PLT_TRAMPOLINES 64
    typedef struct {
        uint64_t target;
        uint64_t tramp_addr;
    } plt_slot_t;
    plt_slot_t plt_slots[MAX_PLT_TRAMPOLINES];
    int plt_slot_count = 0;

    // Process relocations (.rela sections)
    for (int i = 0; i < ehdr->e_shnum; i++) {
        if (shdr[i].sh_type == SHT_RELA) {
            uint32_t target_sec = shdr[i].sh_info;
            if (target_sec >= ehdr->e_shnum || !section_addrs[target_sec]) continue;
            if (shdr[i].sh_link >= ehdr->e_shnum) {
                kfree(module_base);
                kfree(section_addrs);
                return -1;
            }
            const Elf64_Shdr *symsec = &shdr[shdr[i].sh_link];
            if (symsec->sh_type != SHT_SYMTAB || symsec->sh_link >= ehdr->e_shnum ||
                shdr[i].sh_entsize != sizeof(Elf64_Rela) || shdr[i].sh_size % sizeof(Elf64_Rela)) {
                kfree(module_base);
                kfree(section_addrs);
                return -1;
            }
            const Elf64_Shdr *strsec = &shdr[symsec->sh_link];
            if (strsec->sh_type != SHT_STRTAB || symsec->sh_entsize != sizeof(Elf64_Sym) ||
                symsec->sh_size % sizeof(Elf64_Sym)) goto bad_module;
            uint32_t sym_count = (uint32_t)(symsec->sh_size / sizeof(Elf64_Sym));
            uint8_t *target_base = (uint8_t *)section_addrs[target_sec];

            const Elf64_Rela *rela = (const Elf64_Rela *)(data + shdr[i].sh_offset);
            int rela_count = (int)(shdr[i].sh_size / sizeof(Elf64_Rela));

            const Elf64_Sym *syms = (const Elf64_Sym *)(data + symsec->sh_offset);
            const char *sym_strs = (const char *)(data + strsec->sh_offset);

            for (int r = 0; r < rela_count; r++) {
                uint32_t sym_idx = ELF64_R_SYM(rela[r].r_info);
                uint32_t type = ELF64_R_TYPE(rela[r].r_info);
                if (type == 0) continue;
                if (sym_idx >= sym_count) goto bad_module;
                const Elf64_Sym *sym = &syms[sym_idx];

                size_t rel_sz = (type == 1) ? 8 : ((type == 2 || type == 4 || type == 10 || type == 11) ? 4 : 0);
                if (!rel_sz) goto bad_module;
                if (rel_sz && (rela[r].r_offset > shdr[target_sec].sh_size ||
                               rel_sz > shdr[target_sec].sh_size - rela[r].r_offset)) {
                    klog(LOG_ERROR, "LKM: Relocation offset out of bounds.");
                    kfree(module_base);
                    kfree(section_addrs);
                    return -1;
                }

                uint64_t S = 0;
                if (sym->st_shndx == 0 /* SHN_UNDEF */) {
                    if (sym->st_name >= strsec->sh_size || sym_strs[strsec->sh_size-1]) goto bad_module;
                    const char *sname = sym_strs + sym->st_name;
                    S = find_kernel_symbol(sname);
                    if (!S) {
                        klog(LOG_WARN, "LKM: Unresolved symbol '%s'", sname);
                        goto bad_module;
                    }
                } else if (sym->st_shndx < ehdr->e_shnum) {
                    if (!section_addrs[sym->st_shndx] || sym->st_value > shdr[sym->st_shndx].sh_size)
                        goto bad_module;
                    S = section_addrs[sym->st_shndx] + sym->st_value;
                } else goto bad_module;

                uint8_t *P = target_base + rela[r].r_offset;
                int64_t A = rela[r].r_addend;

                if (type == 1 /* R_X86_64_64 */) {
                    *(uint64_t *)P = (uint64_t)(S + A);
                } else if (type == 2 /* R_X86_64_PC32 */ || type == 4 /* R_X86_64_PLT32 */) {
                    int64_t disp = (int64_t)S + A - (int64_t)P;
                    if (disp < -2147483648LL || disp > 2147483647LL) {
                        // Relocation displacement exceeds 32 bits. Route through 64-bit PLT trampoline!
                        if (type != 4 || A != -4) goto bad_module;
                        uint64_t target = S;
                        uint64_t tramp_addr = 0;
                        for (int s = 0; s < plt_slot_count; s++) {
                            if (plt_slots[s].target == target) {
                                tramp_addr = plt_slots[s].tramp_addr;
                                break;
                            }
                        }
                        if (!tramp_addr && plt_slot_count < MAX_PLT_TRAMPOLINES) {
                            uint8_t *tramp = aligned_base + plt_offset + (plt_slot_count * 16);
                            // Instruction: jmp qword ptr [rip + 0]
                            tramp[0] = 0xFF;
                            tramp[1] = 0x25;
                            tramp[2] = 0x00;
                            tramp[3] = 0x00;
                            tramp[4] = 0x00;
                            tramp[5] = 0x00;
                            *(uint64_t *)(tramp + 6) = target;
                            tramp[14] = 0x90;
                            tramp[15] = 0x90;

                            tramp_addr = (uint64_t)tramp;
                            plt_slots[plt_slot_count].target = target;
                            plt_slots[plt_slot_count].tramp_addr = tramp_addr;
                            plt_slot_count++;
                        }
                        if (!tramp_addr) goto bad_module;
                        disp = (int64_t)tramp_addr + A - (int64_t)P;
                    }
                    *(int32_t *)P = (int32_t)disp;
                } else if (type == 10 /* R_X86_64_32 */) {
                    *(uint32_t *)P = (uint32_t)(S + A);
                } else if (type == 11 /* R_X86_64_32S */) {
                    *(int32_t *)P = (int32_t)(S + A);
                }
            }
        }
    }

    // Locate module_init and module_exit symbols
    lkm_init_t init_func = NULL;
    lkm_exit_t exit_func = NULL;
    lkm_can_unload_t guard = NULL;
    bool has_guard = false;

    for (int i = 0; i < ehdr->e_shnum; i++) {
        if (shdr[i].sh_type == SHT_SYMTAB) {
            if (shdr[i].sh_link >= ehdr->e_shnum || shdr[shdr[i].sh_link].sh_type != SHT_STRTAB ||
                shdr[i].sh_entsize != sizeof(Elf64_Sym) || shdr[i].sh_size % sizeof(Elf64_Sym))
                goto bad_module;
            const Elf64_Shdr *strsec = &shdr[shdr[i].sh_link];
            const Elf64_Sym *syms = (const Elf64_Sym *)(data + shdr[i].sh_offset);
            const char *sym_strs = (const char *)(data + strsec->sh_offset);
            int count = (int)(shdr[i].sh_size / sizeof(Elf64_Sym));
            for (int s = 0; s < count; s++) {
                if (syms[s].st_name >= strsec->sh_size || sym_strs[strsec->sh_size-1]) goto bad_module;
                const char *sname = sym_strs + syms[s].st_name;
                if (syms[s].st_shndx < ehdr->e_shnum && section_addrs[syms[s].st_shndx]) {
                    size_t size = shdr[syms[s].st_shndx].sh_size;
                    if (syms[s].st_value >= size) continue;
                    if ((!strcmp(sname, "__lkm_init_ptr") || !strcmp(sname, "__lkm_exit_ptr") ||
                         !strcmp(sname, "__lkm_can_unload_ptr")) &&
                        size - syms[s].st_value < sizeof(void *)) goto bad_module;
                    uint64_t sym_addr = section_addrs[syms[s].st_shndx] + syms[s].st_value;
                    if (strcmp(sname, "__lkm_init_ptr") == 0) {
                        init_func = *(lkm_init_t *)sym_addr;
                    } else if (strcmp(sname, "module_init") == 0) {
                        if (!init_func) init_func = (lkm_init_t)sym_addr;
                    } else if (!strcmp(sname, "__lkm_can_unload_ptr")) {
                        if (has_guard) goto bad_module;
                        guard = *(lkm_can_unload_t *)sym_addr;
                        has_guard = true;
                    } else if (strcmp(sname, "__lkm_exit_ptr") == 0) {
                        exit_func = *(lkm_exit_t *)sym_addr;
                    } else if (strcmp(sname, "module_exit") == 0) {
                        if (!exit_func) exit_func = (lkm_exit_t)sym_addr;
                    }
                }
            }
        }
    }

    bool init_ok = false, exit_ok = !exit_func, guard_ok = !has_guard;
    for (unsigned i = 0; i < ehdr->e_shnum; i++) {
        if (!section_addrs[i] || !(shdr[i].sh_flags & 4)) continue;
        if ((uintptr_t)init_func - section_addrs[i] < shdr[i].sh_size) init_ok = true;
        if ((uintptr_t)exit_func - section_addrs[i] < shdr[i].sh_size) exit_ok = true;
        if ((uintptr_t)guard - section_addrs[i] < shdr[i].sh_size) guard_ok = true;
    }
    if (!init_ok || !exit_ok || !guard_ok) goto bad_module;
    kfree(section_addrs);

    // Create module structure
    kernel_module_t *mod = (kernel_module_t *)kmalloc(sizeof(kernel_module_t));
    if (!mod) {
        kfree(module_base);
        klog(LOG_ERROR, "LKM: Failed to allocate module structure.");
        return -1;
    }

    memset(mod, 0, sizeof(kernel_module_t));
    strncpy(mod->name, "module", sizeof(mod->name) - 1);
    mod->base = module_base; // kfree requires the original allocation
    mod->size = total_size;
    mod->init = init_func;
    mod->exit = exit_func;
    mod->can_unload = guard;
    mod->refcount = 1;
    for (unsigned i=0; i<provider_count; i++) {
        mod->providers[mod->provider_count++] = providers[i];
        providers[i]->refcount++;
    }

    klog(LOG_INFO, "LKM: Module loaded at %p (init=%p, exit=%p).", mod->base, mod->init, mod->exit);

    // Call init function
    if (mod->init) {
        int result = mod->init();
        if (result != 0) {
            klog(LOG_ERROR, "LKM: Module init failed with code %d.", result);
            release_providers(mod);
            kfree(mod);
            kfree(module_base);
            return -1;
        }
        klog(LOG_INFO, "LKM: Module init returned success.");
    }

    *out_module = mod;
    return 0;
bad_module:
    kfree(module_base);
    kfree(section_addrs);
    return -ENOEXEC;
}

static int load_locked(lkm_manager_t *mgr, const char *path) {
    klog(LOG_INFO, "LKM: Loading module from '%s'.", path);

    // Extract basename for module name
    const char *bname = strrchr(path, '/');
    bname = bname ? bname + 1 : path;

    size_t n = strlen(bname);
    if (!n || n >= 64) return -EINVAL;
    char name[64];
    strcpy(name, bname);
    if (n > 3 && !strcmp(name+n-3, ".ko")) name[n-3] = 0;
    if (lkm_find_module(mgr, name)) return -EEXIST;
    char local[MAX_FILENAME_LEN];
    if (path == bname) {
        ksprintf(local, "/lib/modules/%s.ko", name);
        path = local;
    }
    vfs_node_t *node = vfs_resolve_path(vfs_root, path);
    if (!node) {
        klog(LOG_ERROR, "LKM: Module file not found: %s", path);
        return -1;
    }

    if (!(node->flags & VFS_FILE)) return -EINVAL;
    if (node->length > 8u*1024*1024) return -E2BIG;
    if (node->length == 0) {
        klog(LOG_ERROR, "LKM: Module file is empty.");
        return -1;
    }

    uint8_t *buffer = (uint8_t *)kmalloc(node->length);
    if (!buffer) {
        klog(LOG_ERROR, "LKM: Failed to allocate buffer for module.");
        return -1;
    }

    uint32_t bytes_read = vfs_read(node, 0, node->length, buffer);
    if (bytes_read != node->length) {
        klog(LOG_ERROR, "LKM: Failed to read module file.");
        kfree(buffer);
        return -1;
    }

    kernel_module_t *mod = NULL;
    int result = lkm_load_from_buffer(mgr, buffer, bytes_read, &mod);
    kfree(buffer);

    if (result) return result;
    if (!mod) return -ENOEXEC;

    strcpy(mod->name, name);
    mod->next = mgr->modules;
    mgr->modules = mod;
    mgr->module_count++;

    klog(LOG_INFO, "LKM: Module '%s' registered successfully.", mod->name);
    return 0;
}

int lkm_load_module(lkm_manager_t *mgr, const char *path) {
    if (!enter_manager(mgr)) return -EBUSY;
    int rc = load_locked(mgr,path);
    leave_manager(mgr);
    return rc;
}

static void lkm_unload_module_internal(kernel_module_t *mod) {
    if (!mod) return;

    if (mod->exit) {
        klog(LOG_INFO, "LKM: Calling module exit function.");
        mod->exit();
    }

    release_providers(mod);
    if (mod->base) {
        kfree(mod->base);
    }
    kfree(mod);
}

static int unload_locked(lkm_manager_t *mgr, const char *name) {
    klog(LOG_INFO, "LKM: Unloading module '%s'.", name);

    kernel_module_t *mod = mgr->modules;
    kernel_module_t *prev = NULL;

    while (mod) {
        if (strcmp(mod->name, name) == 0) {
            if (mod->refcount > 1) {
                klog(LOG_ERROR, "LKM: Module '%s' in use (refcount=%d).", name, mod->refcount);
                return -EBUSY;
            }

            if (mod->can_unload && !mod->can_unload()) {
                klog(LOG_WARN,"LKM: Module '%s' refused detach",name);
                return -EBUSY;
            }

            if (prev) {
                prev->next = mod->next;
            } else {
                mgr->modules = mod->next;
            }
            mgr->module_count--;

            lkm_unload_module_internal(mod);
            klog(LOG_INFO, "LKM: Module '%s' unloaded successfully.", name);
            return 0;
        }
        prev = mod;
        mod = mod->next;
    }

    klog(LOG_ERROR, "LKM: Module '%s' not found.", name);
    return -1;
}

int lkm_unload_module(lkm_manager_t *mgr, const char *name) {
    if (!enter_manager(mgr)) return -EBUSY;
    int rc = unload_locked(mgr,name);
    leave_manager(mgr);
    return rc;
}

void lkm_list_modules(lkm_manager_t *mgr) {
    if (!enter_manager(mgr)) return;
    klog_print_str("Loaded modules:\n", true);
    klog_print_str("----------------\n", true);

    if (!mgr->modules) {
        klog_print_str("  (none)\n", true);
        leave_manager(mgr);
        return;
    }

    kernel_module_t *mod = mgr->modules;
    while (mod) {
        char buf[128];
        ksprintf(buf, "  %-20s @ %p  [%d refs]\n", mod->name, mod->base, mod->refcount);
        klog_print_str(buf, true);
        mod = mod->next;
    }
    leave_manager(mgr);
}
