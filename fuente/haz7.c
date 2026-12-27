/* haz7: el oído de IALABVOICE con los 7 micros del Echo, como hace Alexa.
 *
 * El gancho del mixer (gancho/gancho.c) deja en /data/mixer_meta/ialab_micros los 9 canales que lee el mixer
 * (S24_3LE, 16 kHz, 256 tramas por bloque: 0-5 el aro, 6 el centro, 7-8 vacíos) y en ialab_altavoz lo que suena.
 * Aquí se hace un haz adaptativo (GEV) que aprende sobre la marcha:
 *   - con música, la dirección dominante de cada banda es el altavoz: lo que no viene de ahí es voz;
 *   - sin música, voz = lo que sube sobre el ruido de fondo;
 *   - covarianza de voz (Rs) y de ruido (Rn) por banda; el filtro es el autovector principal de Rn⁻¹·Rs,
 *     con la fase del micro central, de modo que el haz escucha hacia quien habla y apaga el altavoz.
 * Salida: 256 muestras de 16 bits por bloque (16 ms), con control de volumen, para Vosk.
 * Probado antes en el PC con una grabación real con música (scratchpad vivo7.py). */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

#define HN 512                      /* FFT */
#define HH 256                      /* salto = bloque del mixer */
#define HB (HN / 2 + 1)             /* bandas */
#define HC 7                        /* micros */
#define B_LO 8                      /* bandas para decidir voz/ruido (250 Hz…5 kHz) */
#define B_HI 160

typedef struct { double re, im; } cpx;
static inline cpx cmul(cpx a, cpx b) { return (cpx){ a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re }; }
static inline cpx cmulc(cpx a, cpx b) { return (cpx){ a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im }; }   /* a · conj(b) */
static inline double cabs2(cpx a) { return a.re * a.re + a.im * a.im; }

/* ---------- FFT compleja radix-2 de HN puntos ---------- */
static cpx tw[HN / 2];
static int rev[HN];
static void fft_preparar(void)
{
    for (int k = 0; k < HN / 2; k++) tw[k] = (cpx){ cos(2 * M_PI * k / HN), -sin(2 * M_PI * k / HN) };
    int lg = 0; while ((1 << lg) < HN) lg++;
    for (int i = 0; i < HN; i++) { int r = 0; for (int b = 0; b < lg; b++) if (i >> b & 1) r |= 1 << (lg - 1 - b); rev[i] = r; }
}
static void fft(cpx *x, int inversa)
{
    for (int i = 0; i < HN; i++) if (i < rev[i]) { cpx t = x[i]; x[i] = x[rev[i]]; x[rev[i]] = t; }
    for (int len = 2; len <= HN; len <<= 1) {
        int paso = HN / len;
        for (int i = 0; i < HN; i += len)
            for (int j = 0; j < len / 2; j++) {
                cpx w = tw[j * paso]; if (inversa) w.im = -w.im;
                cpx u = x[i + j], v = cmul(x[i + j + len / 2], w);
                x[i + j] = (cpx){ u.re + v.re, u.im + v.im };
                x[i + j + len / 2] = (cpx){ u.re - v.re, u.im - v.im };
            }
    }
    if (inversa) for (int i = 0; i < HN; i++) { x[i].re /= HN; x[i].im /= HN; }
}

/* ---------- estado ---------- */
static double ventana[HN];
static double entrada[HC][HN];                  /* últimas HN muestras de cada micro */
static double salida_ola[HN];                   /* solape de la síntesis */
static cpx R[HB][HC][HC], Rs[HB][HC][HC], Rn[HB][HC][HC], Rni[HB][HC][HC];
static cpx vdom[HB][HC], filtro[HB][HC];
static double media_ls, var_ls = 1, potencia_sal = 1e-6;
static long tramas, n_voz, n_ruido;
static int listo_ls;

static void cov_ident(cpx M[HC][HC], double d) { memset(M, 0, sizeof(cpx) * HC * HC); for (int i = 0; i < HC; i++) M[i][i].re = d; }

static void haz_reiniciar(void)
{
    fft_preparar();
    for (int i = 0; i < HN; i++) ventana[i] = sqrt(0.5 - 0.5 * cos(2 * M_PI * i / HN));
    memset(entrada, 0, sizeof entrada); memset(salida_ola, 0, sizeof salida_ola);
    for (int b = 0; b < HB; b++) {
        cov_ident(R[b], 1e-12); cov_ident(Rs[b], 1e-12); cov_ident(Rn[b], 1e-12); cov_ident(Rni[b], 1e12);
        for (int c = 0; c < HC; c++) { vdom[b][c] = (cpx){ 1 / sqrt(HC), 0 }; filtro[b][c] = (cpx){ c == 6, 0 }; }
    }
    media_ls = 0; var_ls = 1; listo_ls = 0; potencia_sal = 1e-6; tramas = n_voz = n_ruido = 0;
}

/* inversa de una matriz HC×HC compleja (Gauss-Jordan con pivote); con algo de carga en la diagonal */
static void invertir(cpx A[HC][HC], cpx X[HC][HC])
{
    cpx M[HC][2 * HC];
    double traza = 0; for (int i = 0; i < HC; i++) traza += A[i][i].re;
    double carga = traza / HC * 1e-3 + 1e-14;
    for (int i = 0; i < HC; i++) for (int j = 0; j < 2 * HC; j++)
        M[i][j] = j < HC ? A[i][j] : (cpx){ j - HC == i, 0 };
    for (int i = 0; i < HC; i++) M[i][i].re += carga;
    for (int c = 0; c < HC; c++) {
        int p = c; for (int r = c + 1; r < HC; r++) if (cabs2(M[r][c]) > cabs2(M[p][c])) p = r;
        if (p != c) for (int j = 0; j < 2 * HC; j++) { cpx t = M[c][j]; M[c][j] = M[p][j]; M[p][j] = t; }
        double d = cabs2(M[c][c]); if (d < 1e-300) d = 1e-300;
        cpx inv = { M[c][c].re / d, -M[c][c].im / d };
        for (int j = 0; j < 2 * HC; j++) M[c][j] = cmul(M[c][j], inv);
        for (int r = 0; r < HC; r++) if (r != c) {
            cpx f = M[r][c];
            for (int j = 0; j < 2 * HC; j++) { cpx t = cmul(f, M[c][j]); M[r][j].re -= t.re; M[r][j].im -= t.im; }
        }
    }
    for (int i = 0; i < HC; i++) for (int j = 0; j < HC; j++) X[i][j] = M[i][HC + j];
}

static void acumular(cpx M[HC][HC], const cpx *z, double a)
{
    for (int i = 0; i < HC; i++) for (int j = 0; j < HC; j++) {
        cpx p = cmulc(z[i], z[j]);
        M[i][j].re = (1 - a) * M[i][j].re + a * p.re; M[i][j].im = (1 - a) * M[i][j].im + a * p.im;
    }
}

/* un bloque: 256 tramas de 9 canales S24_3LE (los 7 primeros son micros) → 256 muestras de 16 bits.
   sonando = el altavoz está sacando algo. Devuelve 1 si la trama era voz (para depurar). */
static int haz_bloque(const unsigned char *raw, int canales, int sonando, double ganancia, int16_t *out)
{
    static cpx Z[HB][HC];
    static cpx x[HN];
    for (int c = 0; c < HC; c++) {
        memmove(entrada[c], entrada[c] + HH, sizeof(double) * (HN - HH));
        for (int k = 0; k < HH; k++) {
            const unsigned char *s = raw + ((size_t)k * canales + c) * 3;
            int32_t v = (int32_t)((uint32_t)s[0] << 8 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 24) >> 8;
            entrada[c][HN - HH + k] = v / 8388608.0;
        }
        for (int i = 0; i < HN; i++) x[i] = (cpx){ entrada[c][i] * ventana[i], 0 };
        fft(x, 0);
        for (int b = 0; b < HB; b++) Z[b][c] = x[b];
    }
    /* dirección dominante (una vuelta de iteración de potencia) y lo que no viene de ella */
    double orto = 0, total = 0;
    for (int b = 0; b < HB; b++) {
        acumular(R[b], Z[b], 0.02);
        cpx nv[HC]; double n = 0;
        for (int i = 0; i < HC; i++) { nv[i] = (cpx){ 0, 0 }; for (int j = 0; j < HC; j++) { cpx t = cmul(R[b][i][j], vdom[b][j]); nv[i].re += t.re; nv[i].im += t.im; } n += cabs2(nv[i]); }
        n = sqrt(n) + 1e-300; for (int i = 0; i < HC; i++) { vdom[b][i].re = nv[i].re / n; vdom[b][i].im = nv[i].im / n; }
        if (b >= B_LO && b < B_HI) {
            cpx pr = { 0, 0 }; for (int i = 0; i < HC; i++) { cpx t = cmulc(Z[b][i], vdom[b][i]); pr.re += t.re; pr.im += t.im; }
            for (int i = 0; i < HC; i++) { cpx t = cmul(pr, vdom[b][i]); orto += cabs2((cpx){ Z[b][i].re - t.re, Z[b][i].im - t.im }); total += cabs2(Z[b][i]); }
        }
    }
    double xl = log((sonando ? orto : total) + 1e-300);
    if (!listo_ls) { media_ls = xl; listo_ls = 1; }
    double d = xl - media_ls; media_ls += 0.01 * d; var_ls = 0.99 * var_ls + 0.01 * d * d;
    double sd = sqrt(var_ls);
    int voz = d > sd, ruido = d < 0;
    if (voz) n_voz++;
    if (ruido) n_ruido++;
    for (int b = 0; b < HB; b++) {
        if (voz) acumular(Rs[b], Z[b], 0.05);
        if (ruido) acumular(Rn[b], Z[b], 0.02);
    }
    /* Rn⁻¹ se rehace por turnos (un octavo de las bandas en cada bloque) */
    for (int b = (int)(tramas % 8); b < HB; b += 8) invertir(Rn[b], Rni[b]);
    if (n_voz > 20 && n_ruido > 20)
        for (int b = 0; b < HB; b++) {
            cpx t1[HC], t2[HC]; double n = 0;
            for (int i = 0; i < HC; i++) { t1[i] = (cpx){ 0, 0 }; for (int j = 0; j < HC; j++) { cpx t = cmul(Rs[b][i][j], filtro[b][j]); t1[i].re += t.re; t1[i].im += t.im; } }
            for (int i = 0; i < HC; i++) { t2[i] = (cpx){ 0, 0 }; for (int j = 0; j < HC; j++) { cpx t = cmul(Rni[b][i][j], t1[j]); t2[i].re += t.re; t2[i].im += t.im; } n += cabs2(t2[i]); }
            n = sqrt(n) + 1e-300;
            double fase = atan2(t2[6].im, t2[6].re); cpx rot = { cos(-fase), sin(-fase) };
            for (int i = 0; i < HC; i++) filtro[b][i] = cmul((cpx){ t2[i].re / n, t2[i].im / n }, rot);
        }
    /* salida: y = fᴴ·z por banda, síntesis con solape */
    for (int b = 0; b < HB; b++) {
        cpx y = { 0, 0 }; for (int i = 0; i < HC; i++) { cpx t = cmulc(Z[b][i], filtro[b][i]); y.re += t.re; y.im += t.im; }
        x[b] = y; if (b > 0 && b < HN / 2) x[HN - b] = (cpx){ y.re, -y.im };
    }
    fft(x, 1);
    for (int i = 0; i < HN; i++) salida_ola[i] += x[i].re * ventana[i];
    /* control de volumen: la potencia media de los últimos segundos se lleva a un nivel fijo */
    double p = 0; for (int k = 0; k < HH; k++) p += salida_ola[k] * salida_ola[k];
    p /= HH; potencia_sal = 0.995 * potencia_sal + 0.005 * p;
    double g = 1500.0 / sqrt(potencia_sal + 1e-20) * ganancia / 4.0;
    if (g > 3e6) g = 3e6;
    for (int k = 0; k < HH; k++) { double v = salida_ola[k] * g; out[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
    memmove(salida_ola, salida_ola + HH, sizeof(double) * (HN - HH)); memset(salida_ola + HN - HH, 0, sizeof(double) * HH);
    tramas++;
    return voz;
}

/* ---------- lectura de los anillos del gancho ---------- */
#define ANILLO_MICROS "/data/mixer_meta/ialab_micros"
#define ANILLO_ALTAVOZ "/data/mixer_meta/ialab_altavoz"
struct anillo_l { volatile uint32_t *m; size_t tam_map; uint32_t k; };
static struct anillo_l am, aa;

static int anillo_abrir(struct anillo_l *a, const char *f)
{
    int fd = open(f, O_RDONLY);
    if (fd < 0) return 0;
    uint32_t c[8];
    if (pread(fd, c, sizeof c, 0) != (ssize_t)sizeof c || c[0] != 0x424c4149) { close(fd); return 0; }
    a->tam_map = 64 + (size_t)c[1] * c[5];
    void *m = mmap(NULL, a->tam_map, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return 0;
    a->m = m; a->k = a->m[2];
    return 1;
}
static void anillo_cerrar(struct anillo_l *a) { if (a->m) munmap((void *)a->m, a->tam_map); a->m = NULL; }

static int haz_abrir(void)
{
    if (!anillo_abrir(&am, ANILLO_MICROS)) return 0;
    if (am.m[3] < HC || am.m[6] != 24) { anillo_cerrar(&am); return 0; }
    anillo_abrir(&aa, ANILLO_ALTAVOZ);          /* puede no existir aún (nada ha sonado) */
    /* lo aprendido (dónde está el altavoz, dónde la voz) se guarda entre cierres: tras cada orden el micro se cierra
       para hablar y, si se olvidara, la siguiente orden rápida llegaría con el haz sin aprender */
    static int aprendido;
    if (!aprendido) { haz_reiniciar(); aprendido = 1; }
    else { memset(entrada, 0, sizeof entrada); memset(salida_ola, 0, sizeof salida_ola); }
    return 1;
}
static void haz_cerrar(void) { anillo_cerrar(&am); anillo_cerrar(&aa); }

/* ¿ha sonado algo por el altavoz en el último medio segundo? */
static int altavoz_sonando(void)
{
    static uint32_t ultimo; static double cuando;
    if (!aa.m && !anillo_abrir(&aa, ANILLO_ALTAVOZ)) return 0;
    uint32_t w = aa.m[2];
    if (w != ultimo) {
        ultimo = w;
        /* nivel del último bloque escrito (16 bits): el mixer también escribe silencio */
        uint32_t tam = aa.m[1], ran = aa.m[5];
        const int16_t *s = (const int16_t *)((const unsigned char *)aa.m + 64 + (size_t)((w - 1) % ran) * tam);
        long suma = 0; for (unsigned i = 0; i < tam / 2; i += 8) suma += s[i] < 0 ? -s[i] : s[i];
        if (suma / (long)(tam / 16 + 1) > 30) cuando = ahora();
    }
    return ahora() - cuando < 0.5;
}

/* espera el siguiente bloque de los micros (máximo 1 s) y lo pasa por el haz: 256 muestras en out */
static int haz_leer(int16_t *out, double ganancia, int *era_voz)
{
    double t0 = ahora();
    for (;;) {
        if (am.m[1] == 0 || am.m[0] != 0x424c4149) return 0;
        uint32_t w = am.m[2];
        if (w != am.k) {
            if (w - am.k > am.m[5] - 2) am.k = w - 1;              /* atrás de más: al presente */
            const unsigned char *raw = (const unsigned char *)am.m + 64 + (size_t)(am.k % am.m[5]) * am.m[1];
            int v = haz_bloque(raw, (int)am.m[3], altavoz_sonando(), ganancia, out);
            if (era_voz) *era_voz = v;
            am.k++;
            return 1;
        }
        if (ahora() - t0 > 1.0) return 0;
        usleep(3000);
    }
}
