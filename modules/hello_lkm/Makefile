# Makefile for hello_lkm

CC ?= gcc
K_CFLAGS = -Wall -Wextra -std=c11 -ffreestanding -O2 -I../../src/include \
           -mno-red-zone -m64 -c -fno-stack-protector -nostdlib -fPIC -mgeneral-regs-only

SRC = hello.c
OBJ = hello.o
KO = hello.ko

all: $(KO)

$(KO): $(OBJ)
	cp -f $(OBJ) $(KO)
	# Signing step would happen here with a userspace tool

$(OBJ): $(SRC) ../../src/include/lkm.h ../../src/include/log.h
	$(CC) $(K_CFLAGS) -o $@ $<

clean:
	rm -f *.o *.ko
