#ifndef LKM_H
#define LKM_H

#include <stdint.h>
#include <stddef.h>
#include "vfs.h"

// Module initialization function type
typedef int (*lkm_init_t)(void);
// Module exit function type
typedef void (*lkm_exit_t)(void);
typedef int (*lkm_can_unload_t)(void);

// This version covers the exported symbols, their calling convention and the
// public structures used by modules. Increase it on incompatible changes.
#define LKM_ABI_VERSION 1u
#define LKM_ABI_MAGIC 0x4d4c594bu
#define LKM_MAX_REQUIRES 8
typedef struct { uint32_t magic, version; } lkm_abi_t;
typedef char lkm_name_t[64];

#define LKM_INIT(fn) \
    static const lkm_abi_t __lkm_abi __attribute__((used,section(".kyro.abi"))) = \
        { LKM_ABI_MAGIC, LKM_ABI_VERSION }; \
    int (*__lkm_init_ptr)(void) __attribute__((used,section(".data"))) = fn
#define LKM_REQUIRES(...) \
    static const lkm_name_t __lkm_deps[] __attribute__((used,section(".kyro.requires"))) = { __VA_ARGS__ }; \
    _Static_assert(sizeof(__lkm_deps)/sizeof(lkm_name_t) <= LKM_MAX_REQUIRES, "too many module requirements")
// Return nonzero only when new users are blocked and outstanding work has drained.
#define LKM_CAN_UNLOAD(fn) \
    int (*__lkm_can_unload_ptr)(void) __attribute__((used,section(".data"))) = fn
#define LKM_EXIT(fn) void (*__lkm_exit_ptr)(void) __attribute__((used, section(".data"))) = fn

// Module structure
typedef struct kernel_module {
    char name[64];              // Module name
    void *base;                 // Base address in memory
    size_t size;                // Total size
    lkm_init_t init;            // Init function
    lkm_exit_t exit;            // Exit function
    lkm_can_unload_t can_unload;
    int refcount;               // Manager's own reference plus dependent modules
    unsigned provider_count;
    struct kernel_module *providers[LKM_MAX_REQUIRES];
    struct kernel_module *next; // Linked list
} kernel_module_t;

// LKM Manager structure
typedef struct {
    kernel_module_t *modules;   // List of loaded modules
    int module_count;           // Number of loaded modules
    unsigned char busy;         // Nonblocking serialization across init and exit
} lkm_manager_t;

// Functions
void lkm_manager_init(lkm_manager_t *mgr);
int lkm_load_module(lkm_manager_t *mgr, const char *path);
int lkm_unload_module(lkm_manager_t *mgr, const char *name);
void lkm_list_modules(lkm_manager_t *mgr);

// Global LKM manager
extern lkm_manager_t g_lkm_manager;

#endif // LKM_H
