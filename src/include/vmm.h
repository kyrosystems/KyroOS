#ifndef VMM_H
#define VMM_H

#include <stddef.h>
#include <stdint.h>


#define KERNEL_VIRTUAL_BASE 0xFFFFFFFF80000000
#define PAGE_PRESENT (1 << 0)
#define PAGE_WRITE (1 << 1)
#define PAGE_OWNED (1 << 9) // Software bit: allocator-owned anonymous page
#define PAGE_COW   (1ULL << 10) // Software bit: Copy-on-Write page
#define PAGE_USER (1 << 2)
#define PAGE_NO_CACHE (1 << 4) // Page Write-Through (PWT)
#define PAGE_DISABLE_CACHE (1 << 7) // Page Cache Disable (PCD)

// Combined flags for framebuffer memory mapping
#define PAGE_FRAMEBUFFER (PAGE_PRESENT | PAGE_WRITE | PAGE_NO_CACHE | PAGE_DISABLE_CACHE)
#define PAGE_NO_EXEC (1ULL << 63) // No-Execute bit (NX)
#define PHYSICAL_ADDR_MASK 0x000FFFFFFFFFF000ULL

#include <stdbool.h>

extern uint64_t kernel_hhdm_offset; // Defined in kernel.c
extern bool vmm_nx_supported;

// Function declarations for P_TO_V and V_TO_P equivalents
void *vmm_phys_to_virt(void *phys_addr);
void *vmm_virt_to_phys(void *virt_addr);

// Page Map Level 4
typedef struct {
  uint64_t entries[512];
} pml4_t;

// Page Directory Pointer Table
typedef struct {
  uint64_t entries[512];
} pdpt_t;

// Page Directory
typedef struct {
  uint64_t entries[512];
} pd_t;

// Page Table
typedef struct {
  uint64_t entries[512];
} pt_t;

#define PAGE_SIZE 4096

// Userspace stack definitions
#define USER_STACK_TOP 0x00007FFFFFFFF000ULL
#define USER_SIGTRAMP USER_STACK_TOP
#define USER_STACK_SIZE (32 * PAGE_SIZE) // 128KB userspace stack (optimized RAM)

extern pml4_t *kernel_pml4; // Declared here, defined in vmm.c

void vmm_init();
void vmm_map_page(pml4_t *pml4, void *virt, void *phys, uint64_t flags);
void *vmm_unmap_page(pml4_t *pml4, void *virt);
void vmm_map_page_current(void *virt, void *phys, uint64_t flags);
void *vmm_unmap_page_current(void *virt);
pml4_t *vmm_create_address_space();
pml4_t *vmm_clone_address_space(pml4_t *src_pml4);
bool vmm_handle_page_fault(uint64_t fault_addr, uint64_t err_code);
void vmm_destroy_address_space(pml4_t *pml4);
void vmm_switch_address_space(pml4_t *pml4);
pml4_t *vmm_get_current_pml4();
uint64_t vmm_get_phys_addr(pml4_t *pml4, void *vaddr);
void vmm_memcpy_to_userspace(pml4_t *pml4_target, void *dest_vaddr,
                             const void *src, size_t n);

#endif // VMM_H
