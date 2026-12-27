/* oreja: oye lo mismo que Alexa, sin quitárselo.
 *
 * El mixer de Amazon da a Alexa su audio limpio (micMultiChAsr: con cancelación de eco y haces) en una memoria
 * compartida (ashmem) con 16 bloques de 50 ms.  Solo admite un cliente de reconocimiento: si otro abre el canal,
 * echa a Alexa.  Así que no se abre: se lee la misma memoria desde /proc/<Alexa>/mem, solo leyendo, y cada bloque
 * se copia justo después de que Alexa lo haya leído (sigue intacto hasta que el mixer lo reescribe, ~800 ms).
 *
 * Estructura (sacada de libmixerAPI.so: mixer::DataTrans::ReleaseReadBuff y TailPosToPtr):
 *   +0x34 tamaño total   +0x3c índice de lectura (tail)   +0x40 nº de bloques   +0x44 tamaño de bloque
 *   +0x48 sitio para audio por bloque   bloque k: audio en 0xa8 + k*blk, y detrás su cola: marca 0xBABABEEF,
 *   estado, bytes de audio de verdad (1024 = 16 ms de 2 canales de 16 bits a 16 kHz) y la hora
 *
 * Saca por la salida estándar audio de 16 kHz, 16 bits, un canal (el que se pida; por defecto el 0).
 * Uso (como root): oreja [canal] [segundos] [tubería]   — sin segundos (o 0), sin fin.                                         */
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double ahora(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static int pid_de(const char *nombre)
{
    DIR *d = opendir("/proc"); struct dirent *e; char r[64], c[256];
    if (!d) return -1;
    while ((e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(r, sizeof r, "/proc/%s/cmdline", e->d_name);
        FILE *f = fopen(r, "r"); if (!f) continue;
        size_t n = fread(c, 1, sizeof c - 1, f); fclose(f); c[n] = 0;
        const char *b = strrchr(c, '/'); b = b ? b + 1 : c;
        if (!strcmp(b, nombre)) { int p = atoi(e->d_name); closedir(d); return p; }
    }
    closedir(d);
    return -1;
}

/* la memoria del canal micMultiChAsr de Alexa: el nombre sale de /data/mixer_streams (fichero cuya última línea
   es el tipo), y la dirección de /proc/<pid>/maps */
static unsigned long buscar(int pid, unsigned long *tam)
{
    DIR *d = opendir("/data/mixer_streams"); struct dirent *e; char r[300], l[512], nombre[128] = "";
    if (!d) return 0;
    while ((e = readdir(d)) && !nombre[0]) {
        if (strncmp(e->d_name, "mstream", 7)) continue;
        snprintf(r, sizeof r, "/data/mixer_streams/%s", e->d_name);
        FILE *f = fopen(r, "r"); if (!f) continue;
        char ult[64] = "";
        while (fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; if (*l) snprintf(ult, sizeof ult, "%s", l); }
        fclose(f);
        char pidtxt[16]; snprintf(pidtxt, sizeof pidtxt, "mstream%d_", pid);
        if (!strcmp(ult, getenv("OREJA_FLUJO") ? getenv("OREJA_FLUJO") : "micMultiChAsr") && !strncmp(e->d_name, pidtxt, strlen(pidtxt))) snprintf(nombre, sizeof nombre, "%s", e->d_name);
    }
    closedir(d);
    if (!nombre[0]) return 0;
    snprintf(r, sizeof r, "/proc/%d/maps", pid);
    FILE *f = fopen(r, "r"); if (!f) return 0;
    unsigned long a = 0, b = 0;
    while (fgets(l, sizeof l, f)) if (strstr(l, nombre)) { sscanf(l, "%lx-%lx", &a, &b); break; }
    fclose(f);
    *tam = b - a;
    return a;
}

static uint32_t u32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }

int main(int argc, char **argv)
{
    int canal = argc > 1 ? atoi(argv[1]) : 0;
    double fin = argc > 2 && atof(argv[2]) > 0 ? ahora() + atof(argv[2]) : 0;
    if (argc > 3) {                       /* tubería para ialabvoice (usuario 5100): la crea, y espera a que lea */
        struct stat st;
        if (stat(argv[3], &st) || !S_ISFIFO(st.st_mode)) { unlink(argv[3]); if (mkfifo(argv[3], 0600)) { perror("oreja: mkfifo"); return 1; } }
        if (chown(argv[3], 5100, 5100)) {}
        chmod(argv[3], 0600);
        if (!freopen(argv[3], "w", stdout)) { perror("oreja: abrir la tubería"); return 1; }
    }
    setvbuf(stdout, NULL, _IOFBF, 1 << 14);
    static unsigned char cab[0x100], blk[0x2000];
    static int16_t sal[0x1000];
    for (;;) {
        if (fin && ahora() > fin) return 0;
        int pid = pid_de("PuffinApp");
        unsigned long tam = 0, base = pid > 0 ? buscar(pid, &tam) : 0;
        if (getenv("OREJA_DEPURAR")) fprintf(stderr, "oreja: pid %d base %#lx tam %lu\n", pid, base, tam);
        if (!base) { fprintf(stderr, "oreja: Alexa no tiene su canal abierto; espero\n"); sleep(2); continue; }
        char r[64]; snprintf(r, sizeof r, "/proc/%d/mem", pid);
        int fd = open(r, O_RDONLY);
        if (fd < 0) { perror("oreja: /proc/mem"); sleep(2); continue; }
        /* pread64: las direcciones de Alexa pasan de 2 GB y no caben en el desplazamiento de 32 bits */
        if (pread64(fd, cab, sizeof cab, base) != (ssize_t)sizeof cab) { perror("oreja: leer la cabecera"); close(fd); sleep(1); continue; }
        uint32_t nblk = u32(cab + 0x40), tb = u32(cab + 0x44), td = u32(cab + 0x48), tail = u32(cab + 0x3c);
        if (nblk < 2 || nblk > 64 || tb > sizeof blk || td > tb || tb * nblk + 0xa8 > tam) {
            fprintf(stderr, "oreja: estructura rara (bloques %u, tamaño %u/%u); espero\n", nblk, tb, td); close(fd); sleep(2); continue;
        }
        fprintf(stderr, "oreja: Alexa pid %d, canal en %#lx, %u bloques de %u bytes, saco el canal %d\n", pid, base, nblk, td, canal);
        double ultimo = ahora();
        for (;;) {
            if (fin && ahora() > fin) return 0;
            usleep(10000);
            if (pread64(fd, cab, 0x50, base) != 0x50) break;
            uint32_t t = u32(cab + 0x3c);
            if (canal == -2) { fprintf(stderr, "%.3f tail %u w %u cnt %u/%u libres %u listos %u\n", ahora(), t, u32(cab + 0x38), u32(cab + 4), u32(cab + 8), u32(cab + 0x4c), u32(cab + 0x50)); continue; }
            if (t >= nblk) break;
            if (t == tail) { if (ahora() - ultimo > 3) break; continue; }   /* 3 s sin moverse: Alexa reabrió o paró */
            ultimo = ahora();
            if (canal == -3) {                                                /* volcado entero: tail + toda la memoria */
                static unsigned char todo[0x10000]; unsigned long tt = tam < sizeof todo ? tam : sizeof todo;
                if (pread64(fd, todo, tt, base) == (ssize_t)tt) { fwrite(&t, 4, 1, stdout); fwrite(todo, 1, tt, stdout); }
                tail = t; continue;
            }
            while (tail != t) {                                               /* los bloques que Alexa acaba de leer */
                /* el bloque entero: audio y, detrás, su cola (marca 0xBABABEEF, estado, bytes de audio de verdad, hora) */
                if (pread64(fd, blk, tb, base + 0xa8 + (unsigned long)tail * tb) != (ssize_t)tb) break;
                uint32_t usados = u32(blk + td) == 0xBABABEEF ? u32(blk + td + 8) : 0;
                if (usados > td) usados = 0;
                if (canal < 0) { fwrite(blk, 1, usados, stdout); tail = (tail + 1) % nblk; continue; }   /* -1: en crudo */
                unsigned m = usados / 4;                                      /* 2 canales de 16 bits */
                for (unsigned k = 0; k < m; k++) { int16_t v; memcpy(&v, blk + k * 4 + (canal ? 2 : 0), 2); sal[k] = v; }   /* tal cual: el bit bajo lleva los datos del procesado (detector de voz…); los usa ialabvoice */
                fwrite(sal, 2, m, stdout);
                tail = (tail + 1) % nblk;
            }
            fflush(stdout);
        }
        close(fd);
        fprintf(stderr, "oreja: perdí el canal de Alexa; lo busco otra vez\n");
    }
}
