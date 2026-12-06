/*
 * Counts the calls to memset per call site, for a profile that cannot unwind
 * its stacks (0042, README). Linux, glibc:
 *   gcc -O2 -shared -fPIC -o appels-memset.so appels-memset.c -ldl
 *   LD_PRELOAD=./appels-memset.so ffmpeg_g ...
 * writes /tmp/appels-memset.txt: calls, bytes, object, offset; give the offset
 * to addr2line -f -i -e <object> (the binary with its symbols, ffmpeg_g).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#define N 4096
static struct { uintptr_t ra; unsigned long n; unsigned long long bytes; } t[N];
static void *(*real)(void *, int, size_t);
void *memset(void *d, int c, size_t n)
{
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    unsigned h = (ra >> 2) % N;
    while (t[h].ra && t[h].ra != ra) h = (h + 1) % N;
    __atomic_store_n(&t[h].ra, ra, __ATOMIC_RELAXED);
    __atomic_fetch_add(&t[h].n, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&t[h].bytes, n, __ATOMIC_RELAXED);
    if (!real) real = dlsym(RTLD_NEXT, "memset");
    if (!real) { unsigned char *p = d; while (n--) *p++ = c; return d; }
    return real(d, c, n);
}
__attribute__((destructor)) static void dump(void)
{
    FILE *f = fopen("/tmp/appels-memset.txt", "w");
    for (int i = 0; i < N; i++) if (t[i].ra) {
        Dl_info di; uintptr_t off = t[i].ra;
        if (dladdr((void *)t[i].ra, &di)) off -= (uintptr_t)di.dli_fbase;
        fprintf(f, "%lu %llu %s 0x%lx\n", t[i].n, t[i].bytes, di.dli_fname ? di.dli_fname : "?", (unsigned long)off);
    }
    fclose(f);
}
