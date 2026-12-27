/* lanzar_mixer: arranca el mixer de Amazon como lo hace init (usuario audio, sus grupos, dominio SELinux mixer)
 * pero con el gancho de IALABVOICE precargado.  Uso (root): lanzar_mixer /ruta/libgancho.so [dominio] 
 * Ejecuta una COPIA del mixer (MIXER_COPIA): el original lleva la capacidad de fichero CAP_SYS_NICE, que pone el modo
 * seguro y el enlazador descarta LD_PRELOAD. La prioridad de tiempo real que da esa capacidad se da con RLIMIT_RTPRIO. */
#define MIXER_COPIA "/data/local/ialabvoice/mixer_ialab"
#include <grp.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    gid_t g[] = { 1000, 1004, 1013, 1038, 1050, 2901, 5105, 5118 };
    /* el dominio SELinux «mixer» solo si se pide (argv[2] = "dominio"): el salto de dominio pone el modo seguro y
       el enlazador descarta LD_PRELOAD */
    if (argc > 2 && !strcmp(argv[2], "dominio")) {
        int fd = open("/proc/self/attr/exec", O_WRONLY);
        if (fd < 0 || write(fd, "u:r:mixer:s0", 12) != 12) { perror("dominio mixer"); return 1; }
        close(fd);
    }
    struct rlimit rt = { 99, 99 }, nice = { 40, 40 };
    setrlimit(RLIMIT_RTPRIO, &rt); setrlimit(RLIMIT_NICE, &nice);
    if (setgroups(8, g) || setgid(1005) || setuid(1005)) { perror("usuario audio"); return 1; }
    setenv("LD_PRELOAD", argv[1], 1);
    execl(MIXER_COPIA, "/system/bin/mixer", (char *)NULL);
    perror("exec mixer");
    return 1;
}
