#ifndef _SETJMP_H
#define _SETJMP_H
typedef unsigned long jmp_buf[6];
int setjmp(jmp_buf);
void longjmp(jmp_buf, int) __attribute__((noreturn));
#endif
