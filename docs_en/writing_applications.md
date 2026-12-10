# Add a command

Create `userspace/greet/main.c`. The [userspace build](../userspace/Makefile) discovers directories with a `main.c`, assembles the startup code and links the libraries. Use the native libc API. Run `make -C userspace greet` for a compile check, then `make all` to rebuild the ISO. Boot and type `greet`. An existing VM will continue using its old RAM root.

```c
#include <kyroolib.h>

int main(int argc, char **argv) {
    printf("Hello, %s!\n", argc > 1 ? argv[1] : "KyroOS");
    print_flush();
    return 0;
}
```
