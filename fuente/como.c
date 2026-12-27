/* IALABVOICE · como: ejecuta un programa con otro usuario y grupos (uid gid1,gid2,... programa args...) */
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "uso: como uid gid1,gid2,... programa [args]\n"); return 2; }
    gid_t g[64]; int n = 0;
    for (char *t = strtok(argv[2], ","); t && n < 64; t = strtok(NULL, ",")) g[n++] = (gid_t)atoi(t);
    if (setgroups(n, g) || setgid(g[0]) || setuid((uid_t)atoi(argv[1]))) { perror("como"); return 1; }
    execv(argv[3], argv + 3); perror("execv"); return 1;
}
