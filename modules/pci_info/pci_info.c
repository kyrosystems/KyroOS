#include "lkm.h"
#include "log.h"
#include "pci.h"

static void report(const pci_device_t *d) {
    klog(LOG_INFO, "pci_info: %x:%x class %x", d->vendor_id, d->device_id, d->class_code);
}

static int start(void) {
    pci_visit_devices(report);
    return 0;
}

static void stop(void) {
    klog(LOG_INFO, "pci_info: detached");
}

LKM_INIT(start);
LKM_EXIT(stop);
