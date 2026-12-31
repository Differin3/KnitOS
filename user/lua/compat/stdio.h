#ifndef _STDIO_H
#define _STDIO_H
#include <stddef.h>
#include <stdarg.h>
typedef struct _lua_FILE FILE;
extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;
#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2
#define BUFSIZ 1024
#define L_tmpnam 32
#define TMP_MAX 32
FILE* fopen(const char*, const char*);
FILE* freopen(const char*, const char*, FILE*);
int fclose(FILE*);
size_t fread(void*, size_t, size_t, FILE*);
size_t fwrite(const void*, size_t, size_t, FILE*);
int fflush(FILE*);
int ferror(FILE*);
int feof(FILE*);
void clearerr(FILE*);
int fseek(FILE*, long, int);
long ftell(FILE*);
int fgetc(FILE*);
int getc(FILE*);
int fputc(int, FILE*);
int ungetc(int, FILE*);
char* fgets(char*, int, FILE*);
int fputs(const char*, FILE*);
int puts(const char*);
int putchar(int);
int fprintf(FILE*, const char*, ...);
int vfprintf(FILE*, const char*, va_list);
int printf(const char*, ...);
int vprintf(const char*, va_list);
int sprintf(char*, const char*, ...);
int snprintf(char*, size_t, const char*, ...);
int vsnprintf(char*, size_t, const char*, va_list);
int vsprintf(char*, const char*, va_list);
FILE* tmpfile(void);
char* tmpnam(char*);
int remove(const char*);
int rename(const char*, const char*);
void setbuf(FILE*, char*);
int setvbuf(FILE*, char*, int, size_t);
FILE* popen(const char*, const char*);
int pclose(FILE*);
#endif
