#include "kstring.h"
#include "limine.h"
#include <stddef.h>
#include <stdint.h>
#include "fb.h"
#include "gdt.h"
#include "idt.h"
#include "tss.h"
#include "pmm.h"
#include "heap.h"
#include "thread.h"
#include "log.h"
#include "vfs.h"
#include "pci.h"
#include "ati2d.h"
#include "shell.h"
#include "scheduler.h"
#include "event.h"
#include "keyboard.h"
#include "mouse.h"
#include "rtc.h"
#include "isr.h"
#include "devfs.h"
#include "syscall.h"
#include "kyrofs.h"
#include "lkm.h"
#include "selftest.h"
#include "ip.h"
#include "arp.h"
#include "udp.h"
#include "ide.h"
#include "tcp.h"
#include "smp.h"
#include "fat32.h"
#include "version.h"

static void idle_thread(void *arg) {
    (void)arg;
    while (1) {
        __asm__ volatile("sti; hlt");
        schedule();
    }
}

static void net_worker_thread(void *arg) {
    (void)arg;
    while (1) {
        net_poll();
        thread_sleep(1);
    }
}
#include "dhcp.h"
#include "dns.h"
#include "vmm.h"
#include "elf.h"

__attribute__((used, section(".limine_reqs"))) static volatile struct limine_hhdm_request hhdm_request = {.id = LIMINE_HHDM_REQUEST, .revision = 0};
__attribute__((used, section(".limine_reqs"))) static volatile struct limine_framebuffer_request framebuffer_request = {.id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0};
__attribute__((used, section(".limine_reqs"))) static volatile struct limine_memmap_request memmap_request = {.id = LIMINE_MEMMAP_REQUEST, .revision = 0};
__attribute__((used, section(".limine_reqs"))) static volatile struct limine_module_request module_request = {.id = LIMINE_MODULE_REQUEST, .revision = 0};

uint64_t kernel_hhdm_offset = 0;

void kmain_x64(void) {
    if (hhdm_request.response != NULL) kernel_hhdm_offset = hhdm_request.response->offset;
    // Initialize logging first to capture any early messages
    log_init();
    // Install exception handlers before touching memory management
    gdt_init();
    tss_init();
    idt_init();
    if (!hhdm_request.response || !memmap_request.response) {
        serial_print("BOOT: Missing required Limine memory responses.\n");
        for (;;) __asm__ volatile("cli; hlt");
    }
    pmm_init(memmap_request.response, kernel_hhdm_offset);
    heap_init();
    vmm_init();
    // Initialize the framebuffer if available
    if (framebuffer_request.response != NULL && framebuffer_request.response->framebuffer_count > 0) {
        fb_init(framebuffer_request.response->framebuffers[0]);
        log_update_console_dimensions();
        fb_init_backbuffer();
    }
    // Initialize event handling and timer
    event_init();
    timer_init(100);
    keyboard_init();
    mouse_init();
    rtc_init();
    // Initialize threading and virtual file system
    thread_init();
    smp_init();
    vfs_init();
    fat32_init();
    kyrofs_init(module_request.response);
    devfs_init();
    vfs_mount(vfs_resolve_path(vfs_root, "/dev"), NULL, "devfs");
    ide_init();
    if (kyrofs_restore_root()<0)
        panic("KyroFS: installed root invalid or unavailable. Boot the live ISO for recovery.",NULL);
    syscall_init();
    syscall_audit_table(); // verify dispatch table covers the ABI registry
    // Initialize PCI and enumerate devices
    pci_enumerate();
    extern void kg_init(void);
    kg_init();
    ati2d_init();

    // network stack initialization
    ip_init();
    net_register_loopback(); // lo: deterministic self-test interface
    arp_init();
    udp_init();
    tcp_init();
    dhcp_init();
    dhcp_client_start();
    dns_init(0x08080808); // Google DNS server IP address in hex 
    thread_t *idle_th = thread_create(idle_thread, NULL);
    if (idle_th) strncpy(idle_th->name, "idle", sizeof(idle_th->name) - 1);
    thread_create(net_worker_thread, NULL);
    // Initialize the loadable kernel module manager
    lkm_manager_init(&g_lkm_manager);
    // Load the kernel modules specified in the Limine module request
    klog(LOG_INFO, "%s Ready.", KYROOS_VERSION_STRING);
    selftest_init(); // boot-time integration tests
    // Start userspace init (PID 1) or shell in true Ring 3 userspace
    struct thread *init_th = elf_exec_as_thread_handle("/bin/init", 1, (char *[]){"/bin/init", NULL});
    if (!init_th) {
        init_th = elf_exec_as_thread_handle("/bin/sh", 1, (char *[]){"/bin/sh", NULL});
    }
    if (!init_th) {
        klog(LOG_WARN, "Userspace init not found; launching fallback emergency kernel shell.");
        thread_create(shell_main, NULL);
    }
    // Start the scheduler
    __asm__ __volatile__("sti");
    while (1) { schedule(); __asm__ __volatile__("hlt"); }
}
