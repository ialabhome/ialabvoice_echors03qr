/* IALABVOICE · prueba de convivencia: lee un canal del servicio de audio (micAsr, micMultiChAsr, micRaw…) durante
 * unos segundos y dice cuánto llega y si se corta.  Uso: flujo <canal> <canales> <segundos>                      */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef void *H;
static H (*OpenRecCh)(const char *, unsigned);
static void *(*GetBufRec)(H, int *, unsigned *);
static int (*ReleaseBufRec)(H);
static int (*Close)(H);

static double ahora(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    void *m = dlopen("libmixerAPI.so", RTLD_NOW);
    if (!m) return 1;
    *(void **)&OpenRecCh = dlsym(m, "MixerOpenRecCh"); *(void **)&GetBufRec = dlsym(m, "MixerGetBufRec");
    *(void **)&ReleaseBufRec = dlsym(m, "MixerReleaseBufRec"); *(void **)&Close = dlsym(m, "MixerClose");
    H c = OpenRecCh(argv[1], atoi(argv[2]));
    if (!c) { printf("%s: no abre\n", argv[1]); return 1; }
    FILE *f = argc > 4 ? fopen(argv[4], "wb") : NULL;
    double fin = ahora() + atoi(argv[3]), suma = 0; long bytes = 0, muestras = 0, vacios = 0;
    while (ahora() < fin) {
        int st = 0; unsigned n = 0;
        int16_t *p = GetBufRec(c, &st, &n);
        if (!p) { vacios++; continue; }
        bytes += n;
        if (f) fwrite(p, 1, n, f);
        for (unsigned i = 0; i < n / 2; i++) { suma += (double)p[i] * p[i]; muestras++; }
        ReleaseBufRec(c);
    }
    Close(c);
    if (f) fclose(f);
    printf("%s (%s canal/es): %.1f KB/s, nivel %.0f, cortes %ld\n", argv[1], argv[2], bytes / 1024.0 / atoi(argv[3]),
           muestras ? sqrt(suma / muestras) : 0, vacios);
    return 0;
}
