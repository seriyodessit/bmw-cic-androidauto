/* stdio.h - QNX 6.3 (Dinkumware) stdio. FILE is opaque; stdin/out/err are the libc objects
 * _Stdin/_Stdout/_Stderr (80 bytes each) [V:libc dynsym; car exes reference _Stdout by COPY reloc]. */
#ifndef _QO_STDIO_H
#define _QO_STDIO_H
#include "_qnx_open.h"
typedef struct _Filet FILE;
typedef long fpos_t;
#define EOF (-1)
#define BUFSIZ 1024
#define _IOFBF 0                  /* [V:libc setvbuf mode switch] */
#define _IOLBF 1                  /* [V:libc setvbuf] */
#define _IONBF 2                  /* [V:libc setvbuf] */
__QBEGIN
extern FILE _Stdin, _Stdout, _Stderr;
#define stdin  (&_Stdin)
#define stdout (&_Stdout)
#define stderr (&_Stderr)
int printf(const char *, ...);
int fprintf(FILE *, const char *, ...);
int sprintf(char *, const char *, ...);
int snprintf(char *, size_t, const char *, ...);
int vprintf(const char *, va_list);
int vfprintf(FILE *, const char *, va_list);
int vsprintf(char *, const char *, va_list);
int vsnprintf(char *, size_t, const char *, va_list);
int scanf(const char *, ...);
int sscanf(const char *, const char *, ...);
int fscanf(FILE *, const char *, ...);
FILE *fopen(const char *, const char *);
FILE *fdopen(int, const char *);
int fclose(FILE *);
int fflush(FILE *);
int fputc(int, FILE *);
int fputs(const char *, FILE *);
int putc(int, FILE *);
int putchar(int);
int puts(const char *);
int fgetc(FILE *);
char *fgets(char *, int, FILE *);
size_t fread(void *, size_t, size_t, FILE *);
size_t fwrite(const void *, size_t, size_t, FILE *);
int fseek(FILE *, long, int);
long ftell(FILE *);
int feof(FILE *);
int ferror(FILE *);
int fileno(FILE *);
int setvbuf(FILE *, char *, int, size_t);
void perror(const char *);
int remove(const char *);
int rename(const char *, const char *);
__QEND
#endif
