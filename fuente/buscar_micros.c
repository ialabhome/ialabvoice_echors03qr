/* buscar_micros: localiza en la memoria del mixer de Amazon el búfer donde lee los 9 canales del micro
 * (S24_3LE, 256 tramas = 6912 bytes cada 16 ms). Compara la memoria escribible en dos momentos y lista las
 * zonas que cambian de un tamaño parecido. Solo lee. Uso (root): buscar_micros PID */
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
static void espera_ms(int ms) { struct timespec t = { 0, ms * 1000000L }; nanosleep(&t, NULL); }
int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    char r[64]; snprintf(r, sizeof r, "/proc/%s/maps", argv[1]);
    FILE *m = fopen(r, "r"); if (!m) { perror("maps"); return 1; }
    snprintf(r, sizeof r, "/proc/%s/mem", argv[1]);
    int fd = open(r, O_RDONLY); if (fd < 0) { perror("mem"); return 1; }
    char l[512];
    while (fgets(l, sizeof l, m)) {
        unsigned long a, b; char perm[8]; if (sscanf(l, "%lx-%lx %7s", &a, &b, perm) != 3) continue;
        if (perm[0] != 'r' || perm[1] != 'w') continue;
        unsigned long n = b - a; if (n > (64UL << 20)) continue;
        if (strstr(l, "/dev/") && !strstr(l, "ashmem")) continue;
        unsigned char *x = malloc(n), *y = malloc(n); if (!x || !y) { free(x); free(y); continue; }
        if (pread64(fd, x, n, a) != (ssize_t)n) { free(x); free(y); continue; }
        espera_ms(9);
        if (pread64(fd, y, n, a) != (ssize_t)n) { free(x); free(y); continue; }
        /* zonas que cambian: se agrupan si los cambios están a menos de 64 bytes */
        long ini = -1, fin = -1, cambios = 0;
        for (unsigned long i = 0; i <= n; i++) {
            int d = i < n && x[i] != y[i];
            if (d) { if (ini < 0) ini = i; fin = i; cambios++; }
            if (ini >= 0 && (i == n || (long)i - fin > 64)) {
                long t = fin - ini + 1;
                if (t >= 4000 && t <= 70000) printf("%#lx +%#lx tam %ld cambian %ld  %s", a + ini, ini, t, cambios, strchr(l, '/') ? strchr(l, '/') : (strchr(l, '[') ? strchr(l, '[') : "anon\n"));
                ini = -1; cambios = 0;
            }
        }
        free(x); free(y);
    }
    return 0;
}
