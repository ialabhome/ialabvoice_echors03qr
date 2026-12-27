/* volcar_mem PID DIRECCION BYTES: copia memoria de un proceso a stdout (solo lee; para estudiar el mixer) */
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    if (argc < 4) return 1;
    char r[64]; snprintf(r, sizeof r, "/proc/%s/mem", argv[1]);
    int fd = open(r, O_RDONLY); if (fd < 0) return 1;
    unsigned long a = strtoul(argv[2], 0, 0), n = strtoul(argv[3], 0, 0);
    unsigned char *b = malloc(n); ssize_t k = pread64(fd, b, n, a);
    if (k > 0) fwrite(b, 1, k, stdout);
    return k == (ssize_t)n ? 0 : 2;
}
