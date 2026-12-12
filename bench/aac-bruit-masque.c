/* Bruit d'un encodeur rapporté au seuil de masquage (README.md, 2026-12-12) : sert à comparer
 * des encodeurs entre eux sur un même son, pas à donner une note. Spectre de 2048, 50 bandes
 * de Bark, étalement 27 et 12 dB par Bark, 14 puis 11 dB sous la bande, seuil absolu.
 * Le bruit de substitution et la stéréo d'intensité comptent comme du bruit : ne pas lire
 * la part au-dessus du seuil en stéréo à bas débit.
 *   gcc -O2 -o bruit aac-bruit-masque.c -lm ; ./bruit ref.wav essai.wav canaux (PCM 16 bits, 48 kHz) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <complex.h>
#define N 2048
#define B 50
static float *load(const char *f, int c, long *n)
{
    FILE *p = fopen(f, "rb");
    if (!p)
        exit(2);
    fseek(p, 0, 2);
    long z = ftell(p);
    rewind(p);
    char *b = malloc(z);
    fread(b, 1, z, p);
    fclose(p);
    long o = 12;
    while (memcmp(b + o, "data", 4))
        o += 8 + *(int *)(b + o + 4);
    o += 8;
    *n = (z - o) / 2 / c;
    short *s = (short *)(b + o);
    float *x = malloc(sizeof(float) ** n * c);
    for (long i = 0; i < *n * c; i++)
        x[i] = s[i] / 32768.f;
    free(b);
    return x;
}

static void fft(double complex *a)
{
    for (int i = 1, j = 0; i < N; i++) {
        int k = N >> 1;
        for (; j & k; k >>= 1)
            j ^= k;
        j ^= k;
        if (i < j) {
            double complex t = a[i];
            a[i] = a[j];
            a[j] = t;
        }
    } for (int l = 2; l <= N; l <<= 1) {
        double complex w = cexp(-2 * M_PI * I / l);
        for (int i = 0; i < N; i += l) {
            double complex u = 1;
            for (int k = 0; k < l / 2; k++) {
                double complex p = a[i + k], q = a[i + k + l / 2] * u;
                a[i + k] = p + q;
                a[i + k + l / 2] = p - q;
                u *= w;
}}}}

static double bark(double f)
{
    return 13 * atan(.00076 * f) + 3.5 * atan(pow(f / 7500, 2));
}

static int cmp(const void *a, const void *b)
{
    double x = *(double *)a, y = *(double *)b;
    return (x > y) - (x < y);
}

int main(int c, char **v)
{
    int ch = atoi(v[3]);
    long n, m;
    float *r = load(v[1], ch, &n), *t = load(v[2], ch, &m);
    long best = 0;
    double be = 1e30;
    for (long lag = -2100; lag <= 2100; lag++) {
        double e = 0;
        for (long i = n / 3; i < n / 3 + 6000; i++) {
            if (i + lag < 0 || i + lag >= m)
                continue;
            double d = r[i * ch] - t[(i + lag) * ch];
            e += d * d;
        } if (e < be) {
            be = e;
            best = lag;
        }
    }
    int bi[N / 2];
    double bz[B], ath[B];
    double zmax = bark(20000);
    int cnt[B] = { 0 };
    for (int b = 0; b < B; b++)
        ath[b] = 1e9;
    for (int k = 1; k < N / 2; k++) {
        double f = k * 48000. / N;
        bi[k] = f > 20000 ? -1 : (int)(bark(f) / zmax * (B - 1e-6));
        if (bi[k] >= 0) {
            double q = f / 1000, a =
                3.64 * pow(q, -.8) - 6.5 * exp(-.6 * pow(q - 3.3, 2)) + 1e-3 * pow(q, 4);
            double p = pow(10, (a - 96) / 10) * N * N / 4 * .375;
            if (p < ath[bi[k]])
                ath[bi[k]] = p;
            cnt[bi[k]]++;
        }
    }
    for (int b = 0; b < B; b++)
        bz[b] = (b + .5) * zmax / B;
    double sum = 0, w = 0;
    long tot = 0, over = 0, over6 = 0;
    double *fr = malloc(sizeof(double) * (n / 1024 + 9) * ch);
    long nf = 0;
    static double complex X[N], Y[N];
    for (int k = 0; k < ch; k++) {
        if (ch == 6 && k == 3)
            continue;
        for (long o = 4096; o + N < n - 4096; o += 1024) {
            if (o + best + N >= m)
                break;
            for (int i = 0; i < N; i++) {
                double h = .5 - .5 * cos(2 * M_PI * i / N);
                double x = r[(o + i) * ch + k], y = t[(o + best + i) * ch + k];
                X[i] = x * h;
                Y[i] = (x - y) * h;
            } fft(X);
            fft(Y);
            double E[B] = { 0 }, Q[B] = { 0 };
            for (int i = 1; i < N / 2; i++)
                if (bi[i] >= 0) {
                    E[bi[i]] += creal(X[i] * conj(X[i]));
                    Q[bi[i]] += creal(Y[i] * conj(Y[i]));
                }
            double fs = 0;
            int fn = 0;
            for (int b = 0; b < B; b++) {
                if (!cnt[b])
                    continue;
                double th = 0;
                for (int j = 0; j < B; j++) {
                    double dz = bz[b] - bz[j];
                    th += E[j] * pow(10, -(dz < 0 ? -dz * 27 : dz * 12) / 10);
                }
                th *= pow(10, -(8 + .35 * bz[b] * 0 + (bz[b] < 15 ? 6 : 3)) / 10);
                double a = ath[b] * cnt[b];
                if (th < a)
                    th = a;
                double q = 10 * log10(Q[b] / th + 1e-3);
                fs += pow(10, q / 10);
                fn++;
                tot++;
                sum += q;
                over += q > 0;
                over6 += q > 6;
            }
            fr[nf++] = 10 * log10(fs / fn);
    }}
    qsort(fr, nf, 8, cmp);
    printf
        ("moyen %6.2f dB  bandes>seuil %5.2f %%  >+6dB %5.2f %%  trame 95%% %6.2f dB  (décalage %ld)\n",
         sum / tot, 100. * over / tot, 100. * over6 / tot, fr[nf * 95 / 100], best);
}
