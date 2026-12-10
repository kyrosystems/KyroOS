all: pci_info.ko

pci_info.ko: pci_info.c ../../src/include/lkm.h ../../src/include/pci.h
	$(CC) -std=c11 -O2 -Wall -Wextra -ffreestanding -fPIC -mno-red-zone -mgeneral-regs-only -fno-stack-protector -I../../src/include -c $< -o $@
