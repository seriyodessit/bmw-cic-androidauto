/* dirent.h - QNX 6.3 (32-bit off_t, little endian). struct dirent: d_ino@0 d_ino_hi@4
 * d_offset@8 d_offset_hi@12 d_reclen@16 d_namelen@18 d_name@20 [V:libc readdir 0x17480 reads
 * the 16-bit name length at +18 and the record length at +16, extra data at align8(+28+namelen)]. */
#ifndef _QO_DIRENT_H
#define _QO_DIRENT_H
#include "_qnx_open.h"
struct dirent {
    ino_t d_ino; ino_t d_ino_hi;
    off_t d_offset; off_t d_offset_hi;
    _int16 d_reclen;
    _int16 d_namelen;
    char d_name[1];
};
typedef struct _qo_dir DIR;
__QBEGIN
DIR *opendir(const char *);
struct dirent *readdir(DIR *);
int closedir(DIR *);
__QEND
#endif
