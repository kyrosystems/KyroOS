#include <kyroolib.h>

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: env\nPrint inherited environment variables.\n");
        return 0;
    }
    for (char **e = environ; e && *e; e++) printf("%s\n",*e);
    return 0;
}
