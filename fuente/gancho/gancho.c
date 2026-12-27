/* gancho: se precarga en el mixer de Amazon (LD_PRELOAD). Cada pcm_read de los micros (9 canales, S24_3LE, 16 kHz)
 * pasa al mixer tal cual, y una copia se deja en un anillo compartido para IALABVOICE:
 *   /data/mixer_meta/ialab_micros  = cabecera de 64 bytes + RANURAS ranuras de un periodo cada una.
 * Y lo que el mixer manda al altavoz (pcm_write, la referencia del eco) en /data/mixer_meta/ialab_altavoz, igual.
 * Cabecera: 'IALB', bytes por periodo, periodos escritos (sube 1 en cada lectura), canales, Hz, ranuras.
 * No cambia nada del audio de Alexa: solo copia lo que lee. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct pcm;
struct pcm_config { unsigned channels, rate, period_size, period_count; int format; unsigned start_threshold, stop_threshold, silence_threshold; int avail_min; };
#define PCM_IN 0x10000000
#define RANURAS 64
#define CAB 64

static struct pcm *(*abrir_real)(unsigned, unsigned, unsigned, struct pcm_config *);
static int (*leer_real)(struct pcm *, void *, unsigned);
static int (*escribir_real)(struct pcm *, const void *, unsigned);

struct anillo { const char *fichero; struct pcm *pcm; unsigned canales, hz, bits, tam; volatile uint32_t *cab; unsigned char *datos; };
static struct anillo micros = { "/data/mixer_meta/ialab_micros" }, altavoz = { "/data/mixer_meta/ialab_altavoz" };

static void guardar(struct anillo *a, const void *d, unsigned n)
{
    if (!a->cab || a->tam != n) {
        if (a->cab) { munmap((void *)a->cab, CAB + (size_t)a->tam * RANURAS); a->cab = NULL; }
        int fd = open(a->fichero, O_RDWR | O_CREAT, 0644);
        if (fd < 0) return;
        fchmod(fd, 0644);
        size_t t = CAB + (size_t)n * RANURAS;
        if (ftruncate(fd, t)) { close(fd); return; }
        void *m = mmap(NULL, t, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (m == MAP_FAILED) return;
        a->cab = m; a->datos = (unsigned char *)m + CAB; a->tam = n;
        a->cab[1] = n; a->cab[2] = 0; a->cab[3] = a->canales; a->cab[4] = a->hz; a->cab[5] = RANURAS; a->cab[6] = a->bits;
        __sync_synchronize();
        a->cab[0] = 0x424c4149;   /* 'IALB' */
    }
    uint32_t k = a->cab[2];
    memcpy(a->datos + (size_t)(k % RANURAS) * a->tam, d, n);
    __sync_synchronize();
    a->cab[2] = k + 1;
}

static unsigned bits_de(int formato) { return formato == 0 ? 16 : formato == 1 ? 32 : formato == 2 ? 8 : formato == 3 ? 24 : formato == 4 ? 24 : 0; }

struct pcm *pcm_open(unsigned card, unsigned device, unsigned flags, struct pcm_config *c)
{
    if (!abrir_real) abrir_real = dlsym(RTLD_NEXT, "pcm_open");
    struct pcm *p = abrir_real(card, device, flags, c);
    if (c) {
        struct anillo *a = (flags & PCM_IN) ? (c->channels >= 7 ? &micros : NULL) : &altavoz;
        if (a && (a != &altavoz || device == 23)) { a->pcm = p; a->canales = c->channels; a->hz = c->rate; a->bits = bits_de(c->format); }
    }
    return p;
}

int pcm_read(struct pcm *p, void *d, unsigned n)
{
    if (!leer_real) leer_real = dlsym(RTLD_NEXT, "pcm_read");
    int r = leer_real(p, d, n);
    if (r == 0 && p && p == micros.pcm && n) guardar(&micros, d, n);
    return r;
}

int pcm_write(struct pcm *p, const void *d, unsigned n)
{
    if (!escribir_real) escribir_real = dlsym(RTLD_NEXT, "pcm_write");
    if (p && p == altavoz.pcm && n) guardar(&altavoz, d, n);
    return escribir_real(p, d, n);
}
