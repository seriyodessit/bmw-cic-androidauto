#ifndef _QO_SYS_PATHMGR_H
#define _QO_SYS_PATHMGR_H
#include "../_qnx_open.h"
__QBEGIN
int pathmgr_symlink(const char *path, const char *symlink);   /* [doc] */
int pathmgr_unlink(const char *path);                         /* [doc] */
__QEND
#endif
