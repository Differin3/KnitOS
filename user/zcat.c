#include "lib/util.h"

int main(int argc, char** argv) {
    char* av[40];
    int n = 0;
    av[n++] = (char*)"/tmp/gunzip.elf";
    av[n++] = (char*)"-c";
    for (int i = 1; i < argc && n < 38; i++) av[n++] = argv[i];
    av[n] = 0;
    sys_execve("/tmp/gunzip.elf", av, 0);
    printf("zcat: cannot exec /tmp/gunzip.elf\n");
    return 1;
}
