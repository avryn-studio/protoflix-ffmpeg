/* Durée de la passe avant sur de vrais treillis (aarch64, README, 2026-12-12).
 * Les treillis viennent d'un encodeur d'essai qui écrit les arguments d'un
 * appel sur 997 : step, nact, lam, lamsf[121], act[nact], blo[128], bnc[128],
 * nd et nb entiers. Usage : taskset -c N aac-treillis-reels fichier reps */
#include <stdio.h>
#include <stdlib.h>
#include "libavcodec/aacenc_trellis_protoflix.c"
#include <time.h>
typedef struct { int step, nact; float lam, lamsf[121]; int act[128], blo[128], bnc[128]; float nd[128][NMR_NCAND]; int nb[128][NMR_NCAND]; } T;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
typedef int (*F)(uint8_t *, const float *, const int *, const int *, const int *, int, const int *, int, float, const float *, int);
static uint8_t bp[128][NMR_NCAND];
static int go(F f, T *t) { return f(&bp[0][0], &t->nd[0][0], &t->nb[0][0], t->blo, t->bnc, t->step, t->act, t->nact, t->lam, t->lamsf, 60); }
static int cmpd(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }
int main(int c, char **v)
{
    FILE *f = fopen(v[1], "rb"); int n = 0, max = 1200, reps = atoi(v[2]); T *ts = malloc(max * sizeof(T));
    F fs[] = { nmr_trellis_fwd_vec4, nmr_trellis_fwd_neon }; const char *nm[] = { "vec4", "neon" };
    int h[2]; long bad = 0; double sn[2] = {0}, sb[2] = {0}; int cnt[2] = {0};
    while (n < max && fread(h, 4, 2, f) == 2) {
        T *t = ts + n; memset(t, 0, sizeof(*t)); t->step = h[0]; t->nact = h[1];
        fread(&t->lam, 4, 1, f); fread(t->lamsf, 4, 121, f); fread(t->act, 4, t->nact, f); fread(t->blo, 4, 128, f); fread(t->bnc, 4, 128, f);
        fread(t->nd, 4, 128 * NMR_NCAND, f); if (fread(t->nb, 4, 128 * NMR_NCAND, f) != 128 * NMR_NCAND) break;
        int s = t->step != 1; cnt[s]++; sb[s] += t->nact; for (int k = 0; k < t->nact; k++) sn[s] += t->bnc[t->act[k]]; n++;
    }
    for (int i = 0; i < n; i++) {
        int p[2][128], e[2];
        for (int j = 0; j < 2; j++) { T *t = ts + i; int o = e[j] = go(fs[j], t); for (int k = t->nact - 1; k > 0; k--) { p[j][k] = o; o = bp[k][o]; } p[j][0] = o; }
        for (int j = 1; j < 2; j++) bad += e[j] != e[0] || memcmp(p[j], p[0], ts[i].nact * 4);
    }
    for (int s = 0; s < 2; s++) if (cnt[s]) {
        printf("pas %s : %d treillis, %.1f bandes, %.1f candidats ; us par passe :", s ? ">1" : "1", cnt[s], sb[s] / cnt[s], sn[s] / sb[s]);
        double r[2][7]; volatile int sink = 0;
        for (int pass = 0; pass < 8; pass++) for (int j = 0; j < 2; j++) { double a = now(); for (int q = 0; q < reps; q++) for (int i = 0; i < n; i++) if ((ts[i].step != 1) == s) sink += go(fs[j], ts + i); if (pass) r[j][pass - 1] = (now() - a) / reps / cnt[s] * 1e6; }
        for (int j = 0; j < 2; j++) { qsort(r[j], 7, 8, cmpd); printf("  %s %.2f", nm[j], r[j][3]); } puts("");
    }
    printf("%d treillis, %ld chemins differents\n", n, bad); return bad != 0;
}
