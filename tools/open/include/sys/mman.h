#ifndef _QO_SYS_MMAN_H
#define _QO_SYS_MMAN_H
#include "../_qnx_open.h"
#define PROT_NONE 0x0000
#define PROT_READ 0x0100          /* [V:libusbdi/qconn mmap prot 0x300] */
#define PROT_WRITE 0x0200         /* [V:same] */
#define PROT_EXEC 0x0400          /* [doc] */
#define PROT_NOCACHE 0x0800       /* [V:libusbdi/umass 0xb00] */
#define MAP_SHARED 0x0001         /* [V:qconn mmap64(...,0x300,1,fd,0)] */
#define MAP_PRIVATE 0x0002        /* [V:libusbdi _scalloc 0x80002] */
#define MAP_FIXED 0x0010          /* [doc] */
#define MAP_ANON 0x00080000       /* [V:libusbdi 0x80002] */
#define MAP_FAILED ((void *)-1)   /* [V:qconn compares with -1] */
__QBEGIN
void *mmap(void *, size_t, int, int, int, off_t);
int munmap(void *, size_t);
int shm_open(const char *, int, mode_t);
int shm_unlink(const char *);
__QEND
#endif
