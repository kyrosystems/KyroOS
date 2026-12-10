#include <kyroolib.h>
int main(int argc, char **argv) {
    printf("PORT-C-OK %s\n", argc > 1 ? argv[1] : "guest");
    return 0;
}
