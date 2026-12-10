#ifndef KYRO_PUFF_SETJMP_H
#define KYRO_PUFF_SETJMP_H
// Private GCC non-local jumps for puff's truncated-input path. The only
// longjmp value used by puff is 1, as required by __builtin_longjmp.
typedef void *jmp_buf[5];
#define setjmp(env) __builtin_setjmp(env)
#define longjmp(env, value) __builtin_longjmp(env, value)
#endif
