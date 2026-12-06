/*
 * The driver shared by the harnesses of our patches' parsers (sei_fuzz.c,
 * startcode_fuzz.c, av1_fuzz.c): either libFuzzer's entry point (-DLIBFUZZER),
 * or a loop of generated inputs, mostly well formed with lengths that lie,
 * and some random bytes. Each input is copied into a buffer of its exact
 * size, so that AddressSanitizer catches a read past its end.
 *
 *   <harness> [inputs] [seed]        generated inputs (1 000 000, seed 1)
 *   <harness> 1 1 crash.bin          replays one kept input
 *
 * An input that stops the run (a sanitizer, or a CHECK of the harness) is
 * written to crash.bin, in the current folder.
 *
 * A harness defines, before including this file's users:
 *   static void run(const uint8_t *in, size_t len);    one input
 *   static size_t make(uint8_t *b, size_t cap);         one generated input
 *   static void report(void);                           what was reached
 */
#ifndef PF_FUZZ_MAIN_H
#define PF_FUZZ_MAIN_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t pf_state;
static uint32_t rnd(void)
{
    pf_state = pf_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (uint32_t)(pf_state >> 33);
}

static void run(const uint8_t *in, size_t len);
static size_t make(uint8_t *b, size_t cap);
static void report(void);

static const uint8_t *pf_cur;
static size_t pf_len;
static void pf_keep(void)
{
    FILE *f = fopen("crash.bin", "wb");
    if (f) {
        fwrite(pf_cur, 1, pf_len, f);
        fclose(f);
        fprintf(stderr, "entrée gardée : crash.bin (%zu octets)\n", pf_len);
    }
}
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "échec : %s (%s:%d)\n", #c, __FILE__, __LINE__); \
                                  pf_keep(); abort(); } } while (0)

#if defined(__has_include)
#if __has_include(<sanitizer/common_interface_defs.h>)
#include <sanitizer/common_interface_defs.h>
#define PF_DEATH 1
#endif
#endif

static void run_copy(const uint8_t *in, size_t len)
{
    uint8_t *c = malloc(len ? len : 1);
    if (!c)
        abort();
    memcpy(c, in, len);
    pf_cur = in;
    pf_len = len;
    run(c, len);
    free(c);
}

#ifdef LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    run_copy(data, size);
    return 0;
}
#else
int main(int argc, char **argv)
{
    const long long iters = argc > 1 ? atoll(argv[1]) : 1000000;
    const unsigned long long seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    static uint8_t b[1 << 16];

#ifdef PF_DEATH
    __sanitizer_set_death_callback(pf_keep);
#endif
    pf_state = seed;
    if (argc > 3) {
        FILE *f = fopen(argv[3], "rb");
        size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
        if (f)
            fclose(f);
        run_copy(b, n);
        report();
        return 0;
    }
    for (long long i = 0; i < iters; i++) {
        size_t n;
        if (rnd() % 8 == 0) {           /* random bytes */
            n = rnd() % 512;
            for (size_t k = 0; k < n; k++)
                b[k] = rnd();
        } else {
            n = make(b, sizeof(b));
            const int flips = rnd() % 4 == 0 ? rnd() % 6 : 0;
            for (int k = 0; k < flips && n > 1; k++)
                b[1 + rnd() % (n - 1)] ^= 1u << (rnd() % 8);
            if (n > 1 && rnd() % 8 == 0)
                n = 1 + rnd() % n;      /* cut short */
        }
        run_copy(b, n);
    }
    printf("%lld entrées, graine %llu\n", iters, seed);
    report();
    return 0;
}
#endif
#endif
