/* IALABVOICE: el oído de IALABHOME dentro de un Echo.
 * Oye el audio limpio del Echo (micAsr: ya sin eco y con los cuatro micros juntos), reconoce con Vosk en el propio
 * Echo, y cuando oye el nombre manda la orden a IALABHOME, que la hace y contesta con su voz (WAV) por el altavoz.
 * Lo que tiene que oír (las palabras de la casa, el nombre, la seguridad) lo pide a la casa: nada fijo aquí.
 * Ajustes en /data/local/ialabvoice/ialabvoice.conf (clave=valor): casa, puerto, token, aparato, modo.
 * Las bibliotecas del Echo (libmixerAPI.so) y Vosk se cargan en marcha: nada de Amazon va dentro.               */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <stdint.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <poll.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define DIR "/data/local/ialabvoice"
#define ANILLO "/sys/bus/i2c/devices/0-003f/frame"

typedef void *H;
static H (*OpenRecCh)(const char *, unsigned);
static void *(*GetBufRec)(H, int *, unsigned *);
static int (*ReleaseBufRec)(H);
static H (*OpenPlay)(unsigned, unsigned, unsigned, const char *);
static void *(*GetBufPlay)(H, int *, unsigned *);
static int (*ReleaseBufPlay)(H, unsigned);
static int (*Close)(H);
static unsigned (*GetNumBytes)(H);

/* el chip directo (libtinyalsa del Echo): micros TLV320AIC3101 en 0/24, altavoz TLV320AIC3204 en 0/23 */
struct pcm_config { unsigned channels, rate, period_size, period_count; int format;
                    unsigned start_threshold, stop_threshold, silence_threshold, silence_size, avail_min; int extra[8]; };
static void *(*pcm_open)(unsigned, unsigned, unsigned, struct pcm_config *);
static int (*pcm_is_ready)(void *);
static int (*pcm_read)(void *, void *, unsigned);
static int (*pcm_write)(void *, const void *, unsigned);
static const char *(*pcm_get_error)(void *);
static int (*pcm_close)(void *);
static void *(*mixer_open)(unsigned);
static void *(*mixer_get_ctl_by_name)(void *, const char *);
static int (*mixer_ctl_set_enum_by_string)(void *, const char *);
static void (*mixer_close)(void *);
static int directo;                 /* canal «chip» */
static int de_alexa;
static int de_siete;                /* canal «siete»: los 7 micros (gancho del mixer) con el haz de haz7.c */                /* canal «alexa»: el audio limpio que oye Alexa, leído por la oreja (root) por una tubería */

/* el amplificador externo del altavoz: encendido solo mientras habla (en reposo hace ruido) */
static void amplificador(int on)
{
    void *m = mixer_open(0);
    if (!m) return;
    void *c = mixer_get_ctl_by_name(m, "Ext_Speaker_Amp_Switch");
    if (c) mixer_ctl_set_enum_by_string(c, on ? "On" : "Off");
    mixer_close(m);
}

static void *(*model_new)(const char *);
static int (*model_find_word)(void *, const char *);
static void *(*rec_new_grm)(void *, float, const char *);
static void (*rec_free)(void *);
static int (*v_accept)(void *, const char *, int);
static const char *(*result)(void *);
static const char *(*parcial)(void *);
static void (*rec_reset)(void *);
static void (*set_log)(int);
static void (*set_words)(void *, int);

/* ---------- ajustes ---------- */
static char casa[128] = "127.0.0.1", token[256] = "", aparato[64] = "Echo", modo[16] = "dual", canal[32] = "";
static int puerto = 8124, volumen = 70, ganancia = 4, depurar = 0;   /* volumen % del altavoz (chip) y ganancia de los micros (todos los canales) */

static void leer_ajustes(void)
{
    FILE *f = fopen(DIR "/ialabvoice.conf", "r");
    if (!f) { fprintf(stderr, "sin " DIR "/ialabvoice.conf: uso los de serie\n"); return; }
    char l[512];
    while (fgets(l, sizeof l, f)) {
        char *v = strchr(l, '=');
        if (!v || l[0] == '#') continue;
        *v++ = 0; v[strcspn(v, "\r\n")] = 0;
        if (!strcmp(l, "casa")) snprintf(casa, sizeof casa, "%s", v);
        else if (!strcmp(l, "puerto")) puerto = atoi(v);
        else if (!strcmp(l, "token")) snprintf(token, sizeof token, "%s", v);
        else if (!strcmp(l, "aparato")) snprintf(aparato, sizeof aparato, "%s", v);
        else if (!strcmp(l, "modo")) snprintf(modo, sizeof modo, "%s", v);
        else if (!strcmp(l, "canal")) snprintf(canal, sizeof canal, "%s", v);
        else if (!strcmp(l, "volumen")) volumen = atoi(v);
        else if (!strcmp(l, "ganancia")) ganancia = atoi(v);
        else if (!strcmp(l, "depurar")) depurar = atoi(v);       /* 1 = cada 5 s apunta el sonido que llega y todo lo que entiende */
    }
    fclose(f);
    /* modo dual: Alexa se queda el audio limpio (micAsr) y no se comparte; IALAB oye el micro directo (micRaw).
     * modo simple: solo IALAB y sin nada de Amazon: lee los micros del chip y habla por el chip (canal «chip»;
     * con canal=micAsr usaría el audio limpio del mixer de Amazon). */
    if (!canal[0]) snprintf(canal, sizeof canal, "%s", strcmp(modo, "dual") ? "chip" : "micRaw");
    /* los 7 micros y la oreja necesitan el mixer de Amazon: solo en dual; en simple, el chip directo */
    if (strcmp(modo, "dual") && (!strcmp(canal, "siete") || !strcmp(canal, "alexa"))) snprintf(canal, sizeof canal, "chip");
}

static double ahora(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
#include "haz7.c"                   /* el haz de los 7 micros */

static void log_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void log_(const char *fmt, ...)
{
    time_t t = time(NULL); char h[16]; strftime(h, sizeof h, "%H:%M:%S", localtime(&t));
    va_list a; va_start(a, fmt); printf("%s ", h); vprintf(fmt, a); printf("\n"); va_end(a); fflush(stdout);
}

static int cargar(void)
{
    directo = !strcmp(canal, "chip");
    de_alexa = !strcmp(canal, "alexa");
    de_siete = !strcmp(canal, "siete");
    void *m = dlopen("libmixerAPI.so", RTLD_NOW), *v = dlopen(DIR "/libvosk.so", RTLD_NOW);
    if (!m || !v) { fprintf(stderr, "no carga: %s\n", dlerror()); return -1; }
#define F(l, x, n) if (!(*(void **)&x = dlsym(l, n))) { fprintf(stderr, "falta %s\n", n); return -1; }
    F(m, OpenRecCh, "MixerOpenRecCh") F(m, GetBufRec, "MixerGetBufRec") F(m, ReleaseBufRec, "MixerReleaseBufRec")
    F(m, OpenPlay, "MixerOpenPlay") F(m, GetBufPlay, "MixerGetBufPlay") F(m, ReleaseBufPlay, "MixerReleaseBufPlay")
    F(m, Close, "MixerClose") F(m, GetNumBytes, "MixerGetNumBytes")
    F(v, model_new, "vosk_model_new") F(v, model_find_word, "vosk_model_find_word")
    F(v, rec_new_grm, "vosk_recognizer_new_grm") F(v, rec_free, "vosk_recognizer_free")
    F(v, v_accept, "vosk_recognizer_accept_waveform") F(v, result, "vosk_recognizer_result") F(v, parcial, "vosk_recognizer_partial_result")
    F(v, rec_reset, "vosk_recognizer_reset") F(v, set_log, "vosk_set_log_level") F(v, set_words, "vosk_recognizer_set_words")
    if (directo) {
        void *t = dlopen("libtinyalsa.so", RTLD_NOW);
        if (!t) { fprintf(stderr, "no carga libtinyalsa: %s\n", dlerror()); return -1; }
        F(t, pcm_open, "pcm_open") F(t, pcm_is_ready, "pcm_is_ready") F(t, pcm_read, "pcm_read") F(t, pcm_write, "pcm_write")
        F(t, pcm_get_error, "pcm_get_error") F(t, pcm_close, "pcm_close")
        F(t, mixer_open, "mixer_open") F(t, mixer_get_ctl_by_name, "mixer_get_ctl_by_name")
        F(t, mixer_ctl_set_enum_by_string, "mixer_ctl_set_enum_by_string") F(t, mixer_close, "mixer_close")
        amplificador(0);
    }
    return 0;
}

/* ---------- anillo ---------- */
static void anillo(const char *rgb)
{
    FILE *f = fopen(ANILLO, "w");
    if (!f) return;
    for (int i = 0; i < 12; i++) fputs(rgb, f);
    fputc('\n', f); fclose(f);
}

/* ---------- altavoz ---------- */
/* altavoz directo: pasa el sonido a 48 kHz estéreo (lo que pide el chip) y lo escribe */
static void tocar_chip(const int16_t *pcm, unsigned muestras, unsigned rate, unsigned ch)
{
    struct pcm_config c; memset(&c, 0, sizeof c);
    c.channels = 2; c.rate = 48000; c.period_size = 1024; c.period_count = 4; c.format = 0;   /* S16_LE */
    void *o = NULL;
    for (int i = 0; i < 25; i++) {
        o = pcm_open(0, 23, 0 /* PCM_OUT */, &c);
        if (o && pcm_is_ready(o)) break;
        if (o) { if (i == 24) log_("altavoz del chip: %s", pcm_get_error(o)); pcm_close(o); o = NULL; }
        usleep(20000);
    }
    if (!o) return;
    int16_t b[1024 * 2];
    memset(b, 0, sizeof b); pcm_write(o, b, sizeof b);              /* el chip ya en marcha con silencio… */
    amplificador(1);                                                /* …y entonces el amplificador: sin golpe */
    unsigned frames = ch ? muestras / ch : 0;
    double paso = (double)rate / 48000.0, g = volumen / 100.0;
    double pos = 0; unsigned k = 0;
    while (pos < frames) {                 /* Lanczos (a = 3): sin el «metal» de unir los puntos con rectas */
        int i0 = (int)pos; double fr = pos - i0, v = 0, peso = 0;
        for (int t = -2; t <= 3; t++) {
            double x = t - fr, w = fabs(x) < 1e-9 ? 1 : 3 * sin(M_PI * x) * sin(M_PI * x / 3) / (M_PI * M_PI * x * x);
            int j = i0 + t; if (j < 0) j = 0; if (j >= (int)frames) j = (int)frames - 1;
            double m = 0; for (unsigned q = 0; q < ch; q++) m += pcm[j * ch + q];
            v += w * m / ch; peso += w;
        }
        v = g * v / peso;
        int16_t m = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        b[k * 2] = b[k * 2 + 1] = m;
        if (++k == 1024) { pcm_write(o, b, sizeof b); k = 0; }
        pos += paso;
    }
    memset(b + k * 2, 0, (1024 - k) * 4); pcm_write(o, b, sizeof b);        /* lo que queda + silencio */
    memset(b, 0, sizeof b); pcm_write(o, b, sizeof b); pcm_write(o, b, sizeof b);
    amplificador(0);                                                /* apagado antes de cerrar: sin golpe */
    pcm_close(o);
}

static void tocar(const int16_t *pcm, unsigned muestras, unsigned rate, unsigned ch, const char *tipo)
{
    if (directo) { tocar_chip(pcm, muestras, rate, ch); return; }
    H h = NULL;
    for (int i = 0; i < 25 && !(h = OpenPlay(rate, ch, 16, tipo)); i++) usleep(20000);
    if (!h) { log_("altavoz: no abre %s", tipo); return; }
    unsigned hecho = 0;
    while (hecho < muestras) {
        int st = 0; unsigned cap = 0;
        int16_t *b = GetBufPlay(h, &st, &cap);
        if (!b) { usleep(10000); continue; }
        unsigned n = cap / 2, k = muestras - hecho < n ? muestras - hecho : n;
        memcpy(b, pcm + hecho, k * 2);
        if (k < n) memset(b + k, 0, (n - k) * 2);
        ReleaseBufPlay(h, n * 2); hecho += k;
    }
    for (int i = 0; i < 300 && GetNumBytes(h) > 0; i++) usleep(20000);
    usleep(150000);
    Close(h);
}

static void pitido(double f1, double f2)
{
    static int16_t b[16000 * 3 / 10];
    unsigned n = sizeof b / 2;
    for (unsigned i = 0; i < n; i++) {
        double f = i < n / 2 ? f1 : f2, env = i < 400 ? i / 400.0 : (n - i < 400 ? (n - i) / 400.0 : 1);
        b[i] = (int16_t)(8000 * env * sin(2 * M_PI * f * i / 16000.0));
    }
    tocar(b, n, 16000, 1, "Earcon");
}

/* un WAV de la casa: busca «fmt » y «data» y lo toca */
static void tocar_wav(const unsigned char *w, size_t n)
{
    unsigned rate = 22050, ch = 1, bits = 16;
    size_t i = 12;
    while (i + 8 <= n) {
        unsigned tam = w[i + 4] | w[i + 5] << 8 | w[i + 6] << 16 | (unsigned)w[i + 7] << 24;
        if (!memcmp(w + i, "fmt ", 4) && i + 24 <= n) {
            ch = w[i + 10] | w[i + 11] << 8; rate = w[i + 12] | w[i + 13] << 8 | w[i + 14] << 16 | (unsigned)w[i + 15] << 24;
            bits = w[i + 22] | w[i + 23] << 8;
        } else if (!memcmp(w + i, "data", 4)) {
            if (tam > n - i - 8) tam = n - i - 8;
            if (bits != 16) { log_("altavoz: WAV de %u bits, no lo sé tocar", bits); return; }
            tocar((const int16_t *)(w + i + 8), tam / 2 / ch * ch, rate, ch, "TTS");
            return;
        }
        i += 8 + tam + (tam & 1);
    }
}

/* ---------- la casa (HTTP sencillo) ---------- */
/* Hace la petición y devuelve el cuerpo (malloc) y su tamaño; cabecera X-Respuesta en resp si la hay. */
static unsigned char *http(const char *metodo, const char *ruta, const char *cuerpo, size_t *n, int *codigo,
                           char *resp, size_t tresp)
{
    struct addrinfo pista = {0}, *ai = NULL; char p[8]; snprintf(p, sizeof p, "%d", puerto);
    pista.ai_family = AF_INET; pista.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(casa, p, &pista, &ai)) return NULL;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct timeval to = {20, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &to, sizeof to);
    if (connect(s, ai->ai_addr, ai->ai_addrlen)) { freeaddrinfo(ai); close(s); return NULL; }
    freeaddrinfo(ai);
    char cab[1024];
    int lc = snprintf(cab, sizeof cab, "%s %s HTTP/1.0\r\nHost: %s\r\nAuthorization: Bearer %s\r\nContent-Type: application/json\r\n"
                      "Content-Length: %zu\r\nConnection: close\r\n\r\n", metodo, ruta, casa, token, cuerpo ? strlen(cuerpo) : 0);
    if (write(s, cab, lc) != lc || (cuerpo && write(s, cuerpo, strlen(cuerpo)) < 0)) { close(s); return NULL; }
    size_t cap = 1 << 16, len = 0; unsigned char *b = malloc(cap);
    for (;;) {
        if (len + 4096 > cap) b = realloc(b, cap *= 2);
        ssize_t r = read(s, b + len, cap - len);
        if (r <= 0) break;
        len += r;
    }
    close(s);
    unsigned char *fin = NULL;
    for (size_t i = 0; i + 3 < len; i++) if (!memcmp(b + i, "\r\n\r\n", 4)) { fin = b + i + 4; break; }
    if (!fin) { free(b); return NULL; }
    b[fin - b - 2] = 0;                                         /* las cabeceras, como texto */
    *codigo = atoi(strchr((char *)b, ' ') ? strchr((char *)b, ' ') + 1 : "0");
    if (resp) {
        resp[0] = 0;
        char *x = strcasestr((char *)b, "\nX-Respuesta: ");
        if (x) { x += 14; size_t k = 0; while (*x && *x != '\r' && k + 1 < tresp) {
            if (*x == '%' && x[1] && x[2]) { char hx[3] = {x[1], x[2], 0}; resp[k++] = (char)strtol(hx, NULL, 16); x += 3; }
            else resp[k++] = *x++; } resp[k] = 0; }
    }
    *n = len - (fin - b);
    unsigned char *c = malloc(*n + 1); memcpy(c, fin, *n); c[*n] = 0;
    free(b);
    return c;
}

/* ---------- JSON mínimo: listas de textos y números de lo que manda la casa ---------- */
static int utf8(unsigned c, char *o)
{
    if (c < 0x80) { o[0] = c; return 1; }
    if (c < 0x800) { o[0] = 0xC0 | c >> 6; o[1] = 0x80 | (c & 63); return 2; }
    o[0] = 0xE0 | c >> 12; o[1] = 0x80 | (c >> 6 & 63); o[2] = 0x80 | (c & 63); return 3;
}

/* lee un texto JSON que empieza en p (en la comilla); deja el resultado en o y devuelve dónde acaba */
static const char *texto_json(const char *p, char *o, size_t to)
{
    size_t k = 0; p++;
    while (*p && *p != '"') {
        char t[4]; int m = 1;
        if (*p == '\\') {
            p++;
            if (*p == 'u') { char hx[5] = {p[1], p[2], p[3], p[4], 0}; m = utf8(strtol(hx, NULL, 16), t); p += 5; }
            else { t[0] = *p == 'n' ? '\n' : *p; p++; }
        } else t[0] = *p++;
        for (int i = 0; i < m && k + 1 < to; i++) o[k++] = t[i];
    }
    o[k] = 0;
    return *p ? p + 1 : p;
}

/* la lista JSON de textos «clave»: los devuelve separados por \n en o */
static int lista_json(const char *j, const char *clave, char *o, size_t to)
{
    char c[64]; snprintf(c, sizeof c, "\"%s\":", clave);
    const char *p = strstr(j, c);
    if (!p) return 0;
    p = strchr(p, '[');
    int n = 0; size_t k = 0; o[0] = 0;
    while (p && *p && *p != ']') {
        if (*p == '"') {
            char w[256]; p = texto_json(p, w, sizeof w);
            size_t l = strlen(w);
            if (k + l + 2 < to) { memcpy(o + k, w, l); k += l; o[k++] = '\n'; o[k] = 0; n++; }
        } else p++;
    }
    return n;
}

static double num_json(const char *j, const char *clave, double defecto)
{
    char c[64]; snprintf(c, sizeof c, "\"%s\":", clave);
    const char *p = strstr(j, c);
    return p ? atof(p + strlen(c)) : defecto;
}


/* ---------- si la casa cambia de IP: buscarla en la red ----------
 * Para el usuario final: nada que configurar. Si la casa no contesta, se prueba toda la red del Echo (/24) en el
 * puerto de la casa; la que acepte el token de este aparato es la casa. Se guarda en ialabvoice.conf y se sigue. */
static int mi_red(uint32_t *ip)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0); if (s < 0) return 0;
    const char *nombres[] = { "wlan0", "eth0" };
    for (unsigned i = 0; i < 2; i++) {
        struct ifreq r; memset(&r, 0, sizeof r); snprintf(r.ifr_name, IFNAMSIZ, "%s", nombres[i]);
        if (!ioctl(s, SIOCGIFADDR, &r)) { *ip = ntohl(((struct sockaddr_in *)&r.ifr_addr)->sin_addr.s_addr); close(s); return 1; }
    }
    close(s); return 0;
}

static void guardar_casa(const char *ip)
{
    FILE *f = fopen(DIR "/ialabvoice.conf", "r"); if (!f) return;
    static char todo[8192]; size_t k = 0; char l[512]; int puesta = 0;
    while (fgets(l, sizeof l, f) && k + sizeof l < sizeof todo) {
        if (!strncmp(l, "casa=", 5)) { k += snprintf(todo + k, sizeof todo - k, "casa=%s\n", ip); puesta = 1; }
        else k += snprintf(todo + k, sizeof todo - k, "%s", l);
    }
    fclose(f);
    if (!puesta) k += snprintf(todo + k, sizeof todo - k, "casa=%s\n", ip);
    if ((f = fopen(DIR "/ialabvoice.conf", "w"))) { fwrite(todo, 1, k, f); fclose(f); }
}

static int buscar_casa(void)
{
    static double ultima_vez;
    if (!token[0]) return 0;                                    /* sin token no hay con qué reconocer la casa */
    if (ultima_vez && ahora() - ultima_vez < 60) return 0;      /* como mucho una vez por minuto */
    ultima_vez = ahora();
    uint32_t yo; if (!mi_red(&yo)) { log_("busco la casa: no sé mi red"); return 0; }
    log_("la casa no contesta en %s: la busco en la red", casa);
    static int fd[254]; static struct pollfd pf[254]; static uint32_t ips[254]; int n = 0;
    for (uint32_t h = 1; h < 255; h++) {
        uint32_t ip = (yo & 0xffffff00u) | h; if (ip == yo) continue;
        int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) continue;
        fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(puerto), .sin_addr.s_addr = htonl(ip) };
        connect(s, (struct sockaddr *)&a, sizeof a);
        fd[n] = s; ips[n] = ip; pf[n] = (struct pollfd){ s, POLLOUT, 0 }; n++;
    }
    static int abiertos[254]; int na = 0; double fin = ahora() + 1.5;
    while (ahora() < fin) {
        if (poll(pf, n, 200) <= 0) continue;
        for (int i = 0; i < n; i++) if (pf[i].fd >= 0 && pf[i].revents) {
            int e = 0; socklen_t le = sizeof e; getsockopt(pf[i].fd, SOL_SOCKET, SO_ERROR, &e, &le);
            if (!e && (pf[i].revents & POLLOUT)) abiertos[na++] = i;
            pf[i].fd = -1;
        }
    }
    for (int i = 0; i < n; i++) close(fd[i]);
    char antes[128]; snprintf(antes, sizeof antes, "%s", casa);
    for (int j = 0; j < na; j++) {
        struct in_addr a = { htonl(ips[abiertos[j]]) };
        snprintf(casa, sizeof casa, "%s", inet_ntoa(a));
        size_t nn = 0; int cod = 0;
        unsigned char *r = http("GET", "/api/voz/satelite", NULL, &nn, &cod, NULL, 0);
        int es = r && cod == 200 && strstr((char *)r, "\"token_valido\": true");   /* es la casa que reconoce mi token */
        free(r);
        if (es) {
            if (strcmp(antes, casa)) { log_("casa encontrada en %s (antes %s): la guardo", casa, antes); guardar_casa(casa); }
            return 1;
        }
    }
    snprintf(casa, sizeof casa, "%s", antes);
    log_("no he encontrado la casa en la red (%d con el puerto %d abierto)", na, puerto);
    return 0;
}

/* ---------- lo que tiene que oír ---------- */
static void *modelo, *rec;
static char ultima[64] = "lab";
static double seguridad = 0.55, espera_orden = 6;
static int con_pitido = 1;

static int pedir_vocabulario(void)
{
    size_t n = 0; int cod = 0;
    unsigned char *j = http("GET", "/api/voz/satelite", NULL, &n, &cod, NULL, 0);
    if (!j && buscar_casa()) j = http("GET", "/api/voz/satelite", NULL, &n, &cod, NULL, 0);   /* ¿ha cambiado de IP? */
    if (!j || cod != 200) { log_("la casa no contesta (%s:%d, código %d)%s%s", casa, puerto, cod, j ? ": " : "", j ? (char *)j : ""); free(j); return -1; }
    static char palabras[1 << 17], nombre[4096], ult[512];
    int np = lista_json((char *)j, "palabras", palabras, sizeof palabras);
    lista_json((char *)j, "nombre", nombre, sizeof nombre);
    if (lista_json((char *)j, "ultima", ult, sizeof ult)) { ult[strcspn(ult, "\n")] = 0; snprintf(ultima, sizeof ultima, "%s", ult); }
    seguridad = num_json((char *)j, "seguridad", 0.55); espera_orden = num_json((char *)j, "espera_orden", 6);
    con_pitido = !strstr((char *)j, "\"pitido\": false");
    free(j);
    /* gramática: el nombre como lo dice la gente + las palabras de la casa que este modelo conoce */
    static char g[1 << 18]; size_t k = 0; int usadas = 0;
    k += snprintf(g + k, sizeof g - k, "[");
    for (int vuelta = 0; vuelta < 2; vuelta++) {
        char *lista = vuelta ? palabras : nombre;
        for (char *w = lista; *w; ) {
            char *f = strchr(w, '\n'); if (!f) break; *f = 0;
            if (*w && (vuelta == 0 || model_find_word(modelo, w) >= 0) && k + strlen(w) + 8 < sizeof g) {
                k += snprintf(g + k, sizeof g - k, "%s\"%s\"", usadas ? ", " : "", w); usadas++;
            }
            *f = '\n'; w = f + 1;
        }
    }
    const char *propias[] = {"modo", "dual", "simple", NULL};   /* «IALAB, modo dual / modo simple» */
    for (int i = 0; propias[i]; i++)
        if (model_find_word(modelo, propias[i]) >= 0 && !strstr(g, propias[i]) && k + 20 < sizeof g)
            k += snprintf(g + k, sizeof g - k, "%s\"%s\"", usadas++ ? ", " : "", propias[i]);
    snprintf(g + k, sizeof g - k, "%s\"[unk]\"]", usadas ? ", " : "");
    void *nuevo = rec_new_grm(modelo, 16000.0f, g);
    if (!nuevo) { log_("Vosk no acepta la gramática"); return -1; }
    set_words(nuevo, 1);
    if (rec) rec_free(rec);
    rec = nuevo;
    log_("vocabulario de la casa: %d palabras (%d usadas), nombre termina en «%s», seguridad %.2f", np, usadas, ultima, seguridad);
    return 0;
}

/* palabras del resultado: [{"conf":x, "word":"..."}...]; devuelve cuántas y las deja en w[] / c[] */
static int palabras_de(const char *r, char w[][64], double *c, int max)
{
    int n = 0;
    for (const char *p = strstr(r, "\"conf\""); p && n < max; p = strstr(p + 1, "\"conf\"")) {
        c[n] = atof(strchr(p, ':') + 1);
        const char *q = strstr(p, "\"word\"");
        if (!q) break;
        q = strchr(q + 6, '"');
        texto_json(q, w[n], 64);
        n++;
    }
    return n;
}

/* ---------- la orden ---------- */
static void tocar_respuesta(unsigned char *wav, size_t n, int cod)
{
    if (wav && cod == 200) tocar_wav(wav, n); else pitido(440, 330);
}

/* «modo dual» / «modo simple»: se guarda en los ajustes, se dice y se sale; el lanzador lo arranca en el modo nuevo
 * (y para o arranca Alexa).  Devuelve 1 si la frase era eso. */
static int cambiar_modo(const char *frase)
{
    /* «modo dual», «modo simple»… o la palabra sola, que a veces «modo» se pierde tras decir el nombre */
    const char *nuevo = strstr(frase, "modo dual") || !strcmp(frase, "dual") ? "dual"
                      : strstr(frase, "modo simple") || !strcmp(frase, "simple") || !strcmp(frase, "simples") ? "simple" : NULL;
    if (!nuevo) return 0;
    char todo[2048] = ""; size_t k = 0; char l[512];
    FILE *f = fopen(DIR "/ialabvoice.conf", "r");
    if (f) { while (fgets(l, sizeof l, f)) if (strncmp(l, "modo=", 5) && k + strlen(l) < sizeof todo) { strcpy(todo + k, l); k += strlen(l); } fclose(f); }
    f = fopen(DIR "/ialabvoice.conf", "w");
    if (f) { fprintf(f, "%smodo=%s\n", todo, nuevo); fclose(f); }
    char cuerpo[128]; snprintf(cuerpo, sizeof cuerpo, "{\"decir\": \"Modo %s.\"}", nuevo);
    size_t n = 0; int cod = 0; char resp[128];
    unsigned char *wav = http("POST", "/api/voz/satelite/orden", cuerpo, &n, &cod, resp, sizeof resp);
    log_("cambio a modo %s%s", nuevo, strcmp(nuevo, modo) ? "" : " (ya lo estaba)");
    anillo("ffb400"); tocar_respuesta(wav, n, cod); anillo("000000");
    free(wav);
    if (strcmp(nuevo, modo)) exit(3);                          /* el lanzador lo vuelve a arrancar en el modo nuevo */
    return 1;
}

/* ---------- el micro: el del mixer (micAsr/micRaw) o el chip directo ---------- */
static void *mic_chip;
static int16_t mic_buf[256];
static int oreja_fd = -1;

/* modo escucha del procesado de Amazon: sin él, a los ~1,5 s el cancelador borra la voz como si fuera ruido.
   Alexa lo enciende tras su nombre; IALAB lo enciende tras el suyo y lo apaga al acabar la orden. */
static int escuchando, para_alexa;
static double escucha_desde, ultima_voz;
static void modo_escucha(int si)
{
    if (!de_alexa || escuchando == si) return;
    escuchando = si; escucha_desde = ahora();
    if (!si && para_alexa) { para_alexa = 0; if (depurar) log_("[depurar] modo escucha: lo apaga Alexa"); return; }
    if (system(si ? "lipc-set-prop -i com.doppler.lasp LASP_CMD_SET_LISTENING_MODE 1 >/dev/null 2>&1"
                  : "lipc-set-prop -i com.doppler.lasp LASP_CMD_SET_LISTENING_MODE 0 >/dev/null 2>&1")) {}
    if (depurar) log_("[depurar] modo escucha %s", si ? "encendido" : "apagado");
}

static H mic_abrir(void)
{
    if (de_siete) return haz_abrir() ? (H)&oreja_fd : NULL;
    if (de_alexa) {
        oreja_fd = open(DIR "/oreja.fifo", O_RDONLY);
        return oreja_fd < 0 ? NULL : (H)&oreja_fd;
    }
    if (!directo) return OpenRecCh(canal, 1);
    struct pcm_config c; memset(&c, 0, sizeof c);
    c.channels = 9; c.rate = 16000; c.period_size = 256; c.period_count = 10; c.format = 4;   /* S24_3LE */
    void *p = pcm_open(0, 24, 0x10000000 /* PCM_IN */, &c);
    if (!p || !pcm_is_ready(p)) { if (p) { log_("micros del chip: %s", pcm_get_error(p)); pcm_close(p); } return NULL; }
    mic_chip = p;
    return p;
}
/* 256 muestras de 16 kHz: la media de los 7 micros (los canales 7 y 8 son la referencia del altavoz) */
static const char *mic_leer(H c, unsigned *n)
{
    if (de_siete) {                       /* 256 muestras del haz de los 7 micros */
        int v = 0;
        if (!haz_leer(mic_buf, ganancia, &v)) return NULL;
        if (depurar) {                    /* caja negra: los últimos 30 s del haz, para ver por qué falló una orden */
            static int caja = -1; static long pos;
            if (caja < 0) caja = open(DIR "/caja_haz.pcm", O_WRONLY | O_CREAT, 0644);
            if (caja >= 0) { pwrite(caja, mic_buf, sizeof mic_buf, pos); pos = (pos + sizeof mic_buf) % (16000L * 2 * 30); }
        }
        *n = sizeof mic_buf;
        return (const char *)mic_buf;
    }
    if (de_alexa) {                       /* 256 muestras de la oreja, con la ganancia */
        size_t hay = 0;
        while (hay < sizeof mic_buf) {
            ssize_t r = read(oreja_fd, (char *)mic_buf + hay, sizeof mic_buf - hay);
            if (r <= 0) return NULL;
            hay += (size_t)r;
        }
        /* cada 128 muestras, el bit bajo trae los datos del procesado de Amazon (versión 3.3): marca 0xa5 en las 8
           primeras, ES (5 bits, 94-98) y el detector de voz DNN (2 bits, 113-114). Se usan para el modo escucha. */
        for (int f = 0; f < 256; f += 128) {
            unsigned marca = 0, es = 0, vad;
            for (int i = 0; i < 8; i++) marca = marca << 1 | (mic_buf[f + i] & 1);
            if (marca != 0xa5) continue;
            for (int i = 94; i < 99; i++) es = es << 1 | (mic_buf[f + i] & 1);
            vad = (unsigned)(mic_buf[f + 113] & 1) << 1 | (mic_buf[f + 114] & 1);
            if (vad >= 2 || es >= 20) ultima_voz = ahora();
        }
        for (int k = 0; k < 256; k++) { long v = (long)(mic_buf[k] & ~1) * ganancia; mic_buf[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
        *n = sizeof mic_buf;
        return (const char *)mic_buf;
    }
    if (!directo) {                       /* el micro del mixer llega flojo: la misma ganancia que el chip */
        int st = 0; const char *p = GetBufRec(c, &st, n);
        if (!p || ganancia <= 1) return p;
        static int16_t buf[8192];
        unsigned m = *n / 2 > 8192 ? 8192 : *n / 2;
        for (unsigned k = 0; k < m; k++) { long v = (long)((const int16_t *)p)[k] * ganancia; buf[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
        *n = m * 2;
        return (const char *)buf;
    }
    static unsigned char raw[256 * 27];
    if (pcm_read(c, raw, sizeof raw)) return NULL;
    for (int k = 0; k < 256; k++) {
        long suma = 0;
        for (int ch = 0; ch < 7; ch++) {
            unsigned char *s = raw + k * 27 + ch * 3;
            suma += (int)((unsigned)s[0] << 8 | (unsigned)s[1] << 16 | (unsigned)s[2] << 24) >> 8;
        }
        long v = suma / 7 / 256 * ganancia;                 /* 24 → 16 bits, con algo de ganancia (son micros de lejos) */
        mic_buf[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    *n = sizeof mic_buf;
    return (const char *)mic_buf;
}
static void mic_soltar(H c) { if (!directo && !de_alexa && !de_siete) ReleaseBufRec(c); }
static void mic_cerrar(H c) { if (de_siete) haz_cerrar(); else if (de_alexa) { close(oreja_fd); oreja_fd = -1; } else if (directo) { pcm_close(c); mic_chip = NULL; } else Close(c); }

/* vigilante: si el micro deja de dar sonido (el mixer se queda colgado al cambiar Alexa), se sale y el
   lanzador la arranca otra vez en 5 s */
static volatile double ultimo_audio = 0;
static void *vigilante(void *x)
{
    (void)x;
    for (;;) {
        sleep(2);
        if (ultimo_audio && ahora() - ultimo_audio > 10) { log_("el micro lleva 10 s sin sonido: me reinicio"); _exit(4); }
    }
    return NULL;
}

static void mandar(const char *frase)
{
    ultimo_audio = 0;
    if (cambiar_modo(frase)) return;
    anillo("603c00");                                          /* pensando */
    char cuerpo[1024], esc[700]; size_t k = 0;
    for (const char *p = frase; *p && k + 2 < sizeof esc; p++) { if (*p == '"' || *p == '\\') esc[k++] = '\\'; esc[k++] = *p; }
    esc[k] = 0;
    snprintf(cuerpo, sizeof cuerpo, "{\"frase\": \"%s\", \"aparato\": \"%s\"}", esc, aparato);
    ultimo_audio = 0;                          /* mientras pregunta y habla, el vigilante descansa */
    double t0 = ahora(); size_t n = 0; int cod = 0; char resp[512];
    unsigned char *wav = http("POST", "/api/voz/satelite/orden", cuerpo, &n, &cod, resp, sizeof resp);
    if (!wav && buscar_casa()) wav = http("POST", "/api/voz/satelite/orden", cuerpo, &n, &cod, resp, sizeof resp);   /* ¿otra IP? */
    log_("«%s» → %s (%.2f s)", frase, cod == 200 ? resp : (wav ? (char *)wav : "la casa no contesta"), ahora() - t0);
    anillo("ffb400");                                          /* hablando */
    modo_escucha(0);
    tocar_respuesta(wav, n, cod);
    free(wav);
    anillo("000000");
    ultimo_audio = ahora();
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    setvbuf(stdout, NULL, _IOLBF, 0);
    leer_ajustes();
    if (cargar()) return 1;
    set_log(-1);
    anillo("000000");                          /* al arrancar, el anillo apagado (Alexa o un cambio de modo pueden dejarlo encendido) */
    log_("IALABVOICE · modo %s · oye por %s · casa %s:%d · aparato «%s»", modo, canal, casa, puerto, aparato);
    modelo = model_new(DIR "/modelo");
    if (!modelo) { log_("no carga el modelo de " DIR "/modelo"); return 1; }
    while (pedir_vocabulario()) sleep(10);
    H c = NULL;
    double espero_hasta = 0, vocab_cuando = ahora();
    /* tras el nombre, la orden se va juntando: Vosk corta en cada pausa pequeña («enciende» … «la luz del pasillo»);
       se manda cuando llevas PAUSA s callado, o a los 8 s como mucho */
    const double PAUSA = 0.8;
    char junto[700] = ""; size_t kj = 0; double juntar_hasta = 0, junto_desde = 0;
    int vacios = 0;
    ultimo_audio = ahora();
    pthread_t hv; pthread_create(&hv, NULL, vigilante, NULL);
    for (;;) {
        if (!c && !(c = mic_abrir())) { log_("no abre %s, reintento", canal); sleep(2); continue; }
        unsigned n = 0;
        const char *p = mic_leer(c, &n);
        if (!p) {                         /* sin audio: se reabre, pero sin prisas, para no tumbar el canal a nadie */
            if (++vacios >= 3) { log_("%s no da audio; lo reabro en 5 s", canal); mic_cerrar(c); c = NULL; vacios = 0; sleep(5); ultimo_audio = ahora(); }
            continue;
        }
        vacios = 0;
        ultimo_audio = ahora();
        if (depurar) {
            static double suma, t5; static long cuantas, bytes5;
            for (unsigned k = 0; k + 1 < n; k += 2) { double x = ((const int16_t *)p)[k / 2]; suma += x * x; cuantas++; }
            bytes5 += n;
            if (depurar >= 2) {                      /* 2 = además guarda lo que oye (60 s como mucho) para mirarlo fuera */
                static FILE *fo; static long guardado;
                if (!fo) fo = fopen("/data/local/tmp/oido.pcm", "wb");
                if (fo && guardado < 16000L * 2 * 60) { fwrite(p, 1, n, fo); fflush(fo); guardado += n; }
            }
            if (!t5) t5 = ahora();
            if (ahora() - t5 >= 5) { log_("[depurar] sonido rms %.0f, %.1f KB/s", cuantas ? sqrt(suma / cuantas) : 0, bytes5 / 1024.0 / (ahora() - t5)); suma = 0; cuantas = 0; bytes5 = 0; t5 = ahora(); }
        }
        int final = v_accept(rec, p, (int)n);
        mic_soltar(c);
        if (espero_hasta && ahora() > espero_hasta) { espero_hasta = 0; anillo("000000"); }
        if (de_alexa) {   /* voz (detector de Amazon) → modo escucha, para que el cancelador no se la coma; 1,5 s callado → fuera */
            if (!escuchando && ultima_voz && ahora() - ultima_voz < 0.2) modo_escucha(1);
            if (escuchando && !para_alexa) { static int cada; const char *pr; if (++cada >= 8 && (cada = 0, pr = parcial(rec)) && strstr(pr, "alexa")) para_alexa = 1; }
            if (escuchando && !kj && !espero_hasta && ahora() - ultima_voz > 1.5) modo_escucha(0);
            if (escuchando && ahora() - escucha_desde > 15) modo_escucha(0);             /* nunca encendido de más */
        }
        if (kj && !final) {                                   /* juntando: si sigues hablando, se espera */
            const char *pr = parcial(rec);
            if (pr && !strstr(pr, "\"partial\" : \"\"")) juntar_hasta = ahora() + PAUSA;
            if (ahora() > juntar_hasta || ahora() - junto_desde > 8) {
                mic_cerrar(c); c = NULL; mandar(junto); rec_reset(rec);
                kj = 0; junto[0] = 0; juntar_hasta = 0; espero_hasta = 0;
                continue;
            }
        }
        if (!final) {
            if (!espero_hasta && ahora() - vocab_cuando > 600) { pedir_vocabulario(); vocab_cuando = ahora(); }
            continue;
        }
        const char *r = result(rec);
        if (depurar && strstr(r, "\"text\" : \"\"") == NULL) { char t[300]; const char *q = strstr(r, "\"text\""); snprintf(t, sizeof t, "%s", q ? q : r); t[strcspn(t, "\n")] = 0; log_("[depurar] entendí %s", t); }
        char w[64][64]; double cf[64];
        int nw = palabras_de(r, w, cf, 64), donde = -1;
        if (depurar && nw) { char t[400]; size_t q = 0; for (int i = 0; i < nw && q + 70 < sizeof t; i++) q += snprintf(t + q, sizeof t - q, "%s(%.2f) ", w[i], cf[i]); log_("[depurar] palabras %s", t); }
        if (!nw) continue;
        for (int i = 0; i < nw; i++) if (!strcmp(w[i], ultima) && cf[i] >= seguridad) { donde = i; break; }
        if (kj && donde < 0) {                                /* otro trozo de la orden */
            for (int i = 0; i < nw; i++) if (strcmp(w[i], "[unk]")) kj += snprintf(junto + kj, sizeof junto - kj, " %s", w[i]);
            juntar_hasta = ahora() + PAUSA;
            continue;
        }
        char frase[700] = ""; size_t k = 0;
        int desde = donde >= 0 ? donde + 1 : 0;
        for (int i = desde; i < nw; i++) if (strcmp(w[i], "[unk]")) k += snprintf(frase + k, sizeof frase - k, "%s%s", k ? " " : "", w[i]);
        if (donde >= 0) {
            log_("nombre (%.2f)%s%s", cf[donde], k ? ", con orden: " : "", frase);
            modo_escucha(1); escucha_desde = ahora();
            anillo("ffb400");
            if (k) { kj = snprintf(junto, sizeof junto, "%s", frase); juntar_hasta = ahora() + PAUSA; junto_desde = ahora(); espero_hasta = 0; }
            else {                 /* el micro sigue abierto: lo que digas mientras pita se queda guardado y se entiende */
                if (con_pitido) pitido(880, 1320); espero_hasta = ahora() + espera_orden;
            }
        } else if (espero_hasta && k) {                       /* primer trozo de la orden tras el nombre solo */
            kj = snprintf(junto, sizeof junto, "%s", frase); juntar_hasta = ahora() + PAUSA; junto_desde = ahora(); espero_hasta = 0;
        } else if (espero_hasta) {
            log_("tras el pitido oí algo que no entiendo (%s)", r);
        }
    }
}
