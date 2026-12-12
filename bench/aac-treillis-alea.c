/* nmr_trellis_fwd_vec4 against nmr_trellis_fwd_neon (aarch64), random trellises, ties included */
#include "libavcodec/aacenc_trellis_protoflix.c"
#include <stdio.h>
#include <stdlib.h>
static uint32_t rs = 12345;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static float nd[128][NMR_NCAND];
static int nb[128][NMR_NCAND];
static uint8_t bp4[128][NMR_NCAND], bpn[128][NMR_NCAND];

int main(int argc, char **argv)
{
    long n = argc > 1 ? atol(argv[1]) : 300000, bad = 0, ties = 0;
    for (long t = 0; t < n; t++) {
        int blo[128], bnc[128], act[128], nact = t % 5 ? 1 + rnd() % 49 : 128;
        const int steps[5] = { 1, 8, 3, 2, 4 };
        int step = steps[rnd() % 5], coarse = rnd() & 1;
        float lamsf[121], lam = (rnd() % 1000 + 1) / 97.0f;
        for (int i = 0; i < 121; i++)
            lamsf[i] = lam * (coarse ? (float)(rnd() % 4) : (rnd() % 19));
        for (int b = 0; b < 128; b++) {
            bnc[b] = t & 1 ? 1 + rnd() % 20 : t % 6 ? 1 + rnd() % NMR_NCAND : 93 + rnd() % 4;
            blo[b] = (int)(rnd() % 200) - 50;
            for (int o = 0; o < NMR_NCAND; o++) {
                nd[b][o] = coarse ? (float)(rnd() % 8) : (rnd() % 100000) / 7.0f;
                nb[b][o] = rnd() % (coarse ? 4 : 3000);
            }
        }
        for (int k = 0; k < nact; k++)
            act[k] = (k * 37 + t) % 128;
        memset(bp4, 0xaa, sizeof(bp4)); memset(bpn, 0xaa, sizeof(bpn));
        int r4 = nmr_trellis_fwd_vec4(&bp4[0][0], &nd[0][0], &nb[0][0], blo, bnc, step, act, nact, lam, lamsf, 60);
        int rn = nmr_trellis_fwd_neon(&bpn[0][0], &nd[0][0], &nb[0][0], blo, bnc, step, act, nact, lam, lamsf, 60);
        int diff = r4 != rn;
        for (int k = nact - 1, o4 = r4, on = rn; k > 0 && !diff; k--) {
            o4 = bp4[k][o4]; on = bpn[k][on]; diff = o4 != on;
        }
        ties += coarse;
        if (diff && bad++ < 5)
            printf("case %ld differs (r4 %d rn %d, step %d)\n", t, r4, rn, step);
    }
    printf("%ld cases (%ld with many ties): %ld differ\n", n, ties, bad);
    return bad != 0;
}
