/* chip: lee los micrófonos directamente del chip (TLV320AIC3101, pcm 0/24) con libtinyalsa del Echo.
   Uso: chip <segundos> <salida.raw>  → guarda el canal elegido en s16 16 kHz y dice el nivel de cada canal. */
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pcm_config { unsigned channels, rate, period_size, period_count; int format;
                    unsigned start_threshold, stop_threshold, silence_threshold, silence_size, avail_min; int extra[8]; };
typedef void *(*f_open)(unsigned, unsigned, unsigned, struct pcm_config *);
typedef int (*f_ready)(void *);
typedef int (*f_read)(void *, void *, unsigned);
typedef const char *(*f_err)(void *);
typedef int (*f_close)(void *);

int main(int argc, char **argv)
{
    int segs = argc > 1 ? atoi(argv[1]) : 3;
    void *h = dlopen("libtinyalsa.so", RTLD_NOW);
    if (!h) { printf("sin libtinyalsa: %s\n", dlerror()); return 1; }
    f_open o = (f_open)dlsym(h, "pcm_open"); f_ready ok = (f_ready)dlsym(h, "pcm_is_ready");
    f_read rd = (f_read)dlsym(h, "pcm_read"); f_err er = (f_err)dlsym(h, "pcm_get_error"); f_close cl = (f_close)dlsym(h, "pcm_close");
    void *p = NULL; int fmt = -1;
    for (int f = 4; f >= 3 && !p; f--) {                       /* 4 = S24_3LE, 3 = S24_LE */
        struct pcm_config c; memset(&c, 0, sizeof c);
        c.channels = 9; c.rate = 16000; c.period_size = 256; c.period_count = 10; c.format = f;
        void *q = o(0, 24, 0x10000000 /* PCM_IN */, &c);
        if (q && ok(q)) { p = q; fmt = f; } else { printf("formato %d: %s\n", f, q ? er(q) : "?"); if (q) cl(q); }
    }
    if (!p) return 2;
    int bps = fmt == 4 ? 3 : 4, marco = 9 * bps;
    unsigned char *buf = malloc(256 * marco);
    FILE *out = argc > 2 ? fopen(argv[2], "wb") : NULL;
    double suma[9] = {0}; long n = 0;
    for (int i = 0; i < segs * 16000 / 256; i++) {
        if (rd(p, buf, 256 * marco)) { printf("error leyendo: %s\n", er(p)); break; }
        for (int k = 0; k < 256; k++) {
            for (int ch = 0; ch < 9; ch++) {
                unsigned char *s = buf + k * marco + ch * bps;
                int v = fmt == 4 ? (int)((unsigned)s[0] << 8 | (unsigned)s[1] << 16 | (unsigned)s[2] << 24) >> 8
                                 : (*(int *)s) >> 8;
                suma[ch] += (double)v * v;
                if (out && ch == 0) { short m = (short)(v >> 8); fwrite(&m, 2, 1, out); }
            }
            n++;
        }
    }
    printf("formato %d, %ld marcos; nivel por canal (dB):", fmt, n);
    for (int ch = 0; ch < 9; ch++) printf(" %d:%.0f", ch, 10 * log10(suma[ch] / (n ? n : 1) + 1e-9));
    printf("\n");
    if (out) fclose(out);
    cl(p);
    return 0;
}
