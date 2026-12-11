/* Native KyroOS entry points used by Mesa's offscreen software driver. */
#include <kyroolib.h>
#include <stdio.h>
#include <errno.h>

int64_t os_time_get_nano(void) { return (int64_t)get_ticks() * 10000000; }
const char *os_get_option(const char *name) { return getenv(name); }
void os_log_message(const char *message) { fputs(message, stderr); }

bool os_get_total_physical_memory(uint64_t *size)
{
    struct sysinfo_k info;
    if (sysinfo_k(&info) != 0) return false;
    *size = (uint64_t)info.mem_total_kb * 1024;
    return true;
}

/* The musl arithmetic and ASCII number parser report errors to target errno. */
int *___errno_location(void) { return &errno; }

int mesa_sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = vsprintf(buf, fmt, ap);
    va_end(ap);
    return rc;
}

static int print_to(FILE *out, const char *fmt, va_list ap)
{
    char small[256];
    va_list copy;
    va_copy(copy, ap);
    int size = vsnprintf(small, sizeof small, fmt, copy);
    va_end(copy);
    if (size < 0) return -1;
    if ((size_t)size < sizeof small)
        return fwrite(small, 1, size, out) == (size_t)size ? size : -1;
    char *buf = malloc((size_t)size + 1);
    if (!buf) return -1;
    vsnprintf(buf, (size_t)size + 1, fmt, ap);
    int rc = fwrite(buf, 1, size, out) == (size_t)size ? size : -1;
    free(buf);
    return rc;
}

int mesa_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = print_to(stdout, fmt, ap);
    va_end(ap);
    return rc;
}

int mesa_fprintf(FILE *out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = print_to(out, fmt, ap);
    va_end(ap);
    return rc;
}
