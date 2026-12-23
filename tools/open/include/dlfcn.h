#ifndef _QO_DLFCN_H
#define _QO_DLFCN_H
#include "_qnx_open.h"
#define RTLD_LAZY 0x0001   /* [GUESS, hello_so ran with both 1 and 2 in the car] */
#define RTLD_NOW  0x0002
#define RTLD_GLOBAL 0x0100 /* [GUESS] unused */
__QBEGIN
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
char *dlerror(void);
int dlclose(void *);
__QEND
#endif
