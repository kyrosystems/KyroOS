#include <stddef.h>
#include <stdlib.h>

// Mesa uses placement new for arena allocations and plain new for GLSL data.
// The target builds without exceptions or a dependency on host libstdc++.
void *operator new(size_t bytes)
{
    void *result = malloc(bytes ? bytes : 1);
    if (!result) abort();
    return result;
}
void *operator new[](size_t bytes) { return ::operator new(bytes); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
