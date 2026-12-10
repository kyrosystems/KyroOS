#ifndef KYRO_SHELL_TEST_H
#define KYRO_SHELL_TEST_H

#include <kyroolib.h>

static int test_number(const char *s, int64_t *result) {
    bool negative = *s == '-';
    if (negative || *s == '+') s++;
    if (!*s) return -1;
    uint64_t limit = ((uint64_t)1 << 63) - !negative, value = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        unsigned d = *s - '0';
        if (value > (limit-d)/10) return -1;
        value = value*10+d;
    }
    *result = negative && value ? -(int64_t)(value-1)-1 : (int64_t)value;
    return 0;
}

// Return shell status 0 for true, 1 for false and 2 for invalid expressions.
static int shell_test(int n, char **v) {
    if (!n) return 1;
    if (n == 1) return !*v[0];
    if (n == 3) {
        const char *op = v[1];
        if (!strcmp(op,"=") || !strcmp(op,"==")) return strcmp(v[0],v[2]) != 0;
        if (!strcmp(op,"!=")) return !strcmp(v[0],v[2]);
        int64_t a,b;
        if (!test_number(v[0],&a) && !test_number(v[2],&b)) {
            if (!strcmp(op,"-eq")) return a != b;
            if (!strcmp(op,"-ne")) return a == b;
            if (!strcmp(op,"-lt")) return a >= b;
            if (!strcmp(op,"-gt")) return a <= b;
            if (!strcmp(op,"-le")) return a > b;
            if (!strcmp(op,"-ge")) return a < b;
        }
    }
    if (!strcmp(v[0],"!")) {
        int rc = shell_test(n-1,v+1);
        return rc == 2 ? 2 : !rc;
    }
    if (n != 2) return 2;
    if (!strcmp(v[0],"-n")) return !*v[1];
    if (!strcmp(v[0],"-z")) return !!*v[1];
    if (!strcmp(v[0],"-e")) return access(v[1],F_OK) != 0;
    if (!strcmp(v[0],"-r")) return access(v[1],R_OK) != 0;
    if (!strcmp(v[0],"-w")) return access(v[1],W_OK) != 0;
    if (!strcmp(v[0],"-x")) return access(v[1],X_OK) != 0;
    struct stat st;
    if (!strcmp(v[0],"-d")) return stat(v[1],&st) || !S_ISDIR(st.st_mode);
    if (!strcmp(v[0],"-f")) return stat(v[1],&st) || !S_ISREG(st.st_mode);
    if (!strcmp(v[0],"-s")) return stat(v[1],&st) || !st.st_size;
    return 2;
}
#endif
