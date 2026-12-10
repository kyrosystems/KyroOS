# Build and load a native module

Modules run with full kernel privilege. Use a disposable KyroOS VM, trusted source and no physical disks. Never load a KyroOS object into the host kernel. The ABI tag checks compatibility. It does not authenticate the publisher or sandbox the code.

## Build a first module

Create `modules/my_driver/`. Copy the [PCI example Makefile](../modules/pci_info/Makefile) and replace every `pci_info` with `my_driver`. Keep the dependency on [lkm.h](../src/include/lkm.h). Put the following code in `modules/my_driver/my_driver.c`.

```c
#include "lkm.h"
#include "log.h"

static int start(void) {
    klog(LOG_INFO, "my_driver: attached");
    return 0;
}

static void stop(void) {
    klog(LOG_INFO, "my_driver: detached");
}

LKM_INIT(start);
LKM_EXIT(stop);
```

From the repository root run these commands.

```sh
make -C modules/my_driver
readelf -h modules/my_driver/my_driver.ko
readelf -x .kyro.abi modules/my_driver/my_driver.ko
nm -u modules/my_driver/my_driver.ko
make -j4 all
```

Check for ELF64, little-endian, x86-64, type REL. Use freestanding PIC, no red zone, no stack protector and general-purpose registers only. The loader accepts an object of at most 8 MiB. Every unresolved symbol must appear in `kernel_symbols` in [lkm.c](../src/kernel/lkm.c). The [PCI sample](../modules/pci_info/pci_info.c) uses `pci_visit_devices` to enumerate devices synchronously.

The ISO build stages `.ko` files in `/lib/modules/`. A [KPM](kpm.md) package with `type=module` installs a file there too. Installation and loading are separate operations. Sign in as root in the guest and run the following.

```sh
insmod my_driver
lsmod
rmmod my_driver
```

Look for `my_driver: attached`, one `lsmod` entry with `abi:1  refs:1`, then `my_driver: detached`. An explicit path such as `insmod /tmp/my_driver.ko` is supported. Unload by basename without the suffix.

## Compatibility and references

`LKM_INIT` emits one read-only ELF section named `.kyro.abi`. Its two little-endian 32-bit words contain `LKM_ABI_MAGIC` and `LKM_ABI_VERSION` (currently 1). The loader checks this section before applying relocations or calling module code. Missing, malformed, duplicate or incompatible metadata rejects the object. Rebuild legacy objects from source with the current headers. Keep the ELF symbol and relocation tables. Increase the ABI version when changing an exported function’s calling convention, removing a symbol or changing a shared structure incompatibly.

To hold another module in memory, add `LKM_REQUIRES("hello");` to the example, rebuild and boot the new image. A single declaration accepts up to eight distinct provider basenames. Load each provider first. These are lifetime references. They neither import symbols from other modules nor automatically load packages.

```sh
insmod hello
insmod my_driver
lsmod
rmmod hello
rmmod my_driver
rmmod hello
```

The manager owns one reference. Each loaded consumer adds one. The first `rmmod hello` must report busy with `refs:2`. If initialization fails, the loader drops the extra references. On normal detach it keeps them until the consumer’s exit function returns. A failing initializer must undo its own partial registrations.

A device driver may additionally declare `LKM_CAN_UNLOAD(fn);`, where `int fn(void)` returns zero while busy. Return nonzero only after preventing new users and draining open handles, workers, interrupt callbacks and DMA. The loader calls the hook after checking module references and before removing the module. Returning zero preserves the module and its references. A competing operation may also receive `EBUSY`. There is no forced unload. The loader cannot detect arbitrary retained callbacks automatically. A driver without a safe detach path must refuse unloading.

## Test rejection in QEMU

After `make all`, run `python3 tests/test_lkm.py` or `python3 tests/test_lkm.py --kvm`. The [test](../tests/test_lkm.py) uses GCC, objcopy, xorriso and QEMU. It copies `build/isodir` into a temporary directory, creates invalid and valid test objects, and boots a private BIOS image without host disks or networking. It checks version mismatch, absent and truncated tags, missing providers, failed initialization, reference counts and refusal by the detach hook. None of the test objects are installed on the host.
