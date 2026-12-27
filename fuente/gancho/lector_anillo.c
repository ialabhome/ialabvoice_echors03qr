/* lector_anillo FICHERO [segundos]: saca a stdout, en orden y sin huecos, lo que el gancho deja en un anillo
 * (/data/mixer_meta/ialab_micros o ialab_altavoz). Si se queda atrás más de lo que cabe, salta al presente. */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
static double ahora(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    double fin = argc > 2 ? ahora() + atof(argv[2]) : 0;
    for (;;) {
        int fd = open(argv[1], O_RDONLY);
        if (fd < 0) { sleep(1); continue; }
        uint32_t c[8];
        if (pread(fd, c, sizeof c, 0) != sizeof c || c[0] != 0x424c4149) { close(fd); sleep(1); continue; }
        size_t n = 64 + (size_t)c[1] * c[5];
        volatile uint32_t *m = mmap(NULL, n, PROT_READ, MAP_SHARED, fd, 0);
        close(fd);
        if (m == MAP_FAILED) { sleep(1); continue; }
        uint32_t tam = m[1], ran = m[5], k = m[2];
        fprintf(stderr, "lector: %s, %u canales, %u Hz, %u bits, %u bytes por bloque\n", argv[1], m[3], m[4], m[6], tam);
        double quieto = ahora();
        for (;;) {
            if (fin && ahora() > fin) return 0;
            uint32_t w = m[2];
            if (m[1] != tam) break;                               /* el gancho rehízo el anillo */
            if (w == k) { if (ahora() - quieto > 3) break; usleep(4000); continue; }
            quieto = ahora();
            if (w - k > ran - 2) k = w - 1;                       /* atrás de más: al presente */
            while (k != w) { fwrite((const unsigned char *)m + 64 + (size_t)(k % ran) * tam, 1, tam, stdout); k++; }
            fflush(stdout);
        }
        munmap((void *)m, n);
    }
}
