/* IALABVOICE · prueba 2 (oído): escucha el audio limpio del Echo (micAsr) con Vosk y una gramática corta,
 * como la voz de la Raspberry: primero solo el nombre.  Al oírlo pita y pone el anillo de color.
 * Uso: oido <carpeta_modelo> <segundos> '<gramática JSON>' <última palabra del nombre> [seguridad mínima]                    */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef void *H;
static H (*OpenRec)(const char *);
static void *(*GetBufRec)(H, int *, unsigned *);
static int (*ReleaseBufRec)(H);
static H (*OpenPlay)(unsigned, unsigned, unsigned, const char *);
static void *(*GetBufPlay)(H, int *, unsigned *);
static int (*ReleaseBufPlay)(H, unsigned);
static int (*Close)(H);
static unsigned (*GetNumBytes)(H);

static void *(*model_new)(const char *);
static void *(*rec_new_grm)(void *, float, const char *);
static int (*accept)(void *, const char *, int);
static const char *(*result)(void *);
static void (*set_log)(int);
static void (*set_words)(void *, int);

static double ahora(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static int cargar(void)
{
    void *m = dlopen("libmixerAPI.so", RTLD_NOW), *v = dlopen("/data/local/ialabvoice/libvosk.so", RTLD_NOW);
    if (!m || !v) { fprintf(stderr, "no carga: %s\n", dlerror()); return -1; }
#define F(l, x, n) if (!(*(void **)&x = dlsym(l, n))) { fprintf(stderr, "falta %s\n", n); return -1; }
    F(m, OpenRec, "MixerOpenRec") F(m, GetBufRec, "MixerGetBufRec") F(m, ReleaseBufRec, "MixerReleaseBufRec")
    F(m, OpenPlay, "MixerOpenPlay") F(m, GetBufPlay, "MixerGetBufPlay") F(m, ReleaseBufPlay, "MixerReleaseBufPlay")
    F(m, Close, "MixerClose") F(m, GetNumBytes, "MixerGetNumBytes")
    F(v, model_new, "vosk_model_new") F(v, rec_new_grm, "vosk_recognizer_new_grm")
    F(v, accept, "vosk_recognizer_accept_waveform") F(v, result, "vosk_recognizer_result") F(v, set_log, "vosk_set_log_level") F(v, set_words, "vosk_recognizer_set_words")
    return 0;
}

static void anillo(const char *rgb)
{
    FILE *f = fopen("/sys/bus/i2c/devices/0-003f/frame", "w");
    if (!f) return;
    for (int i = 0; i < 12; i++) fputs(rgb, f);
    fputc('\n', f); fclose(f);
}

static void pitido(void)
{
    H h = NULL;
    for (int i = 0; i < 25 && !(h = OpenPlay(16000, 1, 16, "Earcon")); i++) usleep(20000);
    if (!h) return;
    int total = 16000 * 2 / 10, hecho = 0;
    while (hecho < total) {
        int st = 0; unsigned cap = 0;
        int16_t *b = GetBufPlay(h, &st, &cap);
        if (!b) { usleep(10000); continue; }
        unsigned n = cap / 2, k;
        for (k = 0; k < n && hecho < total; k++, hecho++) {
            double env = hecho < 500 ? hecho / 500.0 : (total - hecho < 500 ? (total - hecho) / 500.0 : 1);
            b[k] = (int16_t)(9000 * env * sin(2 * M_PI * 1046 * hecho / 16000.0));
        }
        for (; k < n; k++) b[k] = 0;
        ReleaseBufPlay(h, n * 2);
    }
    for (int i = 0; i < 50 && GetNumBytes(h) > 0; i++) usleep(20000);
    Close(h);
}

/* ¿Está el nombre?  Vale cualquier forma que acabe en «lab» (ia lab, ya lab, y a lab, a lab…) si Vosk está seguro de
 * esa palabra: devuelve su seguridad (0 = no está). */
static double seguridad_nombre(const char *json, const char *ultima)
{
    double mejor = 0;
    char clave[64]; snprintf(clave, sizeof clave, "\"word\" : \"%s\"", ultima);
    for (const char *w = strstr(json, clave); w; w = strstr(w + 1, clave)) {
        const char *c = w;                              /* la seguridad va antes, en el mismo objeto */
        while (c > json && *c != '{') c--;
        const char *k = strstr(c, "\"conf\" : ");
        if (k && k < w) { double v = atof(strchr(k + 6, ':') + 1); if (v > mejor) mejor = v; }
    }
    return mejor;
}

int main(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "uso: oido modelo segundos gramatica formas\n"); return 2; }
    if (cargar()) return 1;
    set_log(-1);
    double t0 = ahora();
    void *modelo = model_new(argv[1]);
    if (!modelo) { fprintf(stderr, "no carga el modelo\n"); return 1; }
    void *rec = rec_new_grm(modelo, 16000.0f, argv[3]);
    set_words(rec, 1);
    double minimo = argc > 5 ? atof(argv[5]) : 0.55;
    printf("modelo cargado en %.1f s\n", ahora() - t0); fflush(stdout);
    H c = OpenRec("micAsr");
    if (!c) { fprintf(stderr, "no abre micAsr\n"); return 1; }
    anillo("000a08");
    double fin = ahora() + atoi(argv[2]), cpu = 0; long bloques = 0;
    while (ahora() < fin) {
        int st = 0; unsigned n = 0;
        const char *p = GetBufRec(c, &st, &n);
        if (!p) continue;
        double a = ahora();
        int final = accept(rec, p, (int)n);
        cpu += ahora() - a; bloques++;
        ReleaseBufRec(c);
        if (final) {
            const char *r = result(rec);
            const char *t = strstr(r, "\"text\"");
            if (!t || strstr(t, "\"text\" : \"\"")) continue;
            double seg = seguridad_nombre(r, argv[4]);
            char texto[200]; snprintf(texto, sizeof texto, "%s", strchr(t, ':') + 2); *strchr(texto, '\n') = 0;
            printf("[%5.1f s] oído %-28s seguridad «%s» %.2f%s\n", ahora() - t0, texto, argv[4], seg,
                   seg >= minimo ? "  ==> NOMBRE" : ""); fflush(stdout);
            if (seg >= minimo) { anillo("00c8b4"); pitido(); usleep(600000); anillo("000a08"); }
        }
    }
    Close(c); anillo("000000");
    printf("bloques %ld, CPU de Vosk %.1f%% de un núcleo\n", bloques, 100 * cpu / atoi(argv[2]));
    return 0;
}
