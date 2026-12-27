/* IALABVOICE · prueba 1: graba unos segundos del audio limpio del Echo (micAsr, ya sin eco y con haces),
 * lo guarda en WAV, hace sonar un pitido por el canal de avisos (Earcon) y pinta el anillo.
 * Usa el servicio de audio que ya trae el Echo (libmixerAPI.so) cargándolo en marcha: nada de Amazon va dentro de este
 * programa.  Uso: prueba <segundos> <salida.wav> [RRGGBB del anillo]                                                  */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void *H;
static H (*OpenRec)(const char *);
static void *(*GetBufRec)(H, int *, unsigned *);
static int (*ReleaseBufRec)(H);
static H (*OpenPlay)(unsigned, unsigned, unsigned, const char *);
static void *(*GetBufPlay)(H, int *, unsigned *);
static int (*ReleaseBufPlay)(H, unsigned);
static int (*Close)(H);
static unsigned (*GetRate)(H), (*GetNumCh)(H), (*GetBits)(H), (*GetNumBytes)(H);

static int cargar(void)
{
    void *l = dlopen("libmixerAPI.so", RTLD_NOW);
    if (!l) { fprintf(stderr, "no carga libmixerAPI.so: %s\n", dlerror()); return -1; }
#define F(v, n) if (!(*(void **)&v = dlsym(l, n))) { fprintf(stderr, "falta %s\n", n); return -1; }
    F(OpenRec, "MixerOpenRec") F(GetBufRec, "MixerGetBufRec") F(ReleaseBufRec, "MixerReleaseBufRec")
    F(OpenPlay, "MixerOpenPlay") F(GetBufPlay, "MixerGetBufPlay") F(ReleaseBufPlay, "MixerReleaseBufPlay")
    F(Close, "MixerClose") F(GetRate, "MixerGetRate") F(GetNumCh, "MixerGetNumCh")
    F(GetBits, "MixerGetSampleSizeBits") F(GetNumBytes, "MixerGetNumBytes")
    return 0;
}

static void cabecera_wav(FILE *f, unsigned rate, unsigned ch, unsigned bits, unsigned datos)
{
    unsigned br = rate * ch * bits / 8, ba = ch * bits / 8, t = 36 + datos;
    fwrite("RIFF", 1, 4, f); fwrite(&t, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    unsigned s16 = 16; uint16_t pcm = 1, c = ch, b = bits, a = ba;
    fwrite(&s16, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&c, 2, 1, f); fwrite(&rate, 4, 1, f);
    fwrite(&br, 4, 1, f); fwrite(&a, 2, 1, f); fwrite(&b, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&datos, 4, 1, f);
}

static void anillo(const char *rgb)
{
    FILE *f = fopen("/sys/bus/i2c/devices/0-003f/frame", "w");
    if (!f) { perror("anillo"); return; }
    for (int i = 0; i < 12; i++) fputs(rgb, f);
    fputc('\n', f); fclose(f);
}

static void pitido(void)
{
    H h = NULL;
    for (int i = 0; i < 25 && !(h = OpenPlay(16000, 1, 16, "Earcon")); i++) usleep(20000);
    if (!h) { fprintf(stderr, "pitido: no abre Earcon\n"); return; }
    int total = 16000 * 3 / 10, hecho = 0;               /* 0,3 s a 880 Hz, con subida y bajada suaves */
    while (hecho < total) {
        int st = 0; unsigned cap = 0;
        int16_t *b = GetBufPlay(h, &st, &cap);
        if (!b) { usleep(10000); continue; }
        unsigned n = cap / 2, k;
        for (k = 0; k < n && hecho < total; k++, hecho++) {
            double env = hecho < 800 ? hecho / 800.0 : (total - hecho < 800 ? (total - hecho) / 800.0 : 1);
            b[k] = (int16_t)(9000 * env * sin(2 * M_PI * 880 * hecho / 16000.0));
        }
        for (; k < n; k++) b[k] = 0;
        ReleaseBufPlay(h, n * 2);
    }
    for (int i = 0; i < 100 && GetNumBytes(h) > 0; i++) usleep(20000);
    usleep(200000);
    Close(h);
}

int main(int argc, char **argv)
{
    int seg = argc > 1 ? atoi(argv[1]) : 5;
    const char *sal = argc > 2 ? argv[2] : "/data/local/tmp/ialabvoice.wav";
    if (cargar()) return 1;
    anillo(argc > 3 ? argv[3] : "00c8b4");
    pitido();
    H c = OpenRec("micAsr");
    if (!c) { fprintf(stderr, "no abre micAsr\n"); return 1; }
    unsigned rate = GetRate(c), ch = GetNumCh(c), bits = GetBits(c);
    if (rate == 0 || rate > 192000) { rate = 16000; ch = 1; bits = 16; }   /* micAsr: 16 kHz mono 16 bits */
    printf("micAsr: %u Hz, %u canal(es), %u bits\n", rate, ch, bits);
    FILE *f = fopen(sal, "wb");
    if (!f) { perror(sal); return 1; }
    cabecera_wav(f, rate, ch, bits, 0);
    unsigned quiero = rate * ch * bits / 8 * seg, tengo = 0, vacios = 0;
    double suma = 0; long muestras = 0; int pico = 0;
    while (tengo < quiero && vacios < 5) {
        int st = 0; unsigned n = 0;
        int16_t *p = GetBufRec(c, &st, &n);
        if (!p) { vacios++; continue; }
        vacios = 0;
        fwrite(p, 1, n, f); tengo += n;
        for (unsigned i = 0; i < n / 2; i++) { int v = abs(p[i]); suma += (double)p[i] * p[i]; muestras++; if (v > pico) pico = v; }
        ReleaseBufRec(c);
    }
    Close(c);
    fseek(f, 0, SEEK_SET); cabecera_wav(f, rate, ch, bits, tengo); fclose(f);
    double rms = muestras ? sqrt(suma / muestras) : 0;
    printf("grabado %u bytes (%.1f s), nivel medio %.0f, pico %d%s\n", tengo, (double)tengo / (rate * ch * bits / 8),
           rms, pico, muestras && pico == 0 ? "  <- TODO CEROS" : "");
    pitido();
    anillo("000000");
    return tengo ? 0 : 1;
}
