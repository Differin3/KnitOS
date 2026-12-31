#ifndef _UNISTD_H
#define _UNISTD_H
#include <stddef.h>
typedef long ssize_t;
typedef int pid_t;
ssize_t read(int, void*, size_t);
ssize_t write(int, const void*, size_t);
int close(int);
long lseek(int, long, int);
int getpid(void);
int isatty(int);
unsigned int sleep(unsigned int);
int unlink(const char*);
#endif
