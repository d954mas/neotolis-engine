#ifndef NT_FS_H
#define NT_FS_H

#include "core/nt_types.h"

#ifdef __EMSCRIPTEN__
#error "nt_fs is native-only: the browser has no filesystem -- request the bytes with nt_http"
#endif

/* Reads a whole file, blocking; the path is what fopen takes, the ANSI code page on Windows. The caller frees the bytes
 * with free(). Returns NULL and sets *size to 0 when the file is missing, unreadable or empty, or memory ran out. */
uint8_t *nt_fs_read_file(const char *path, uint32_t *size);

#endif /* NT_FS_H */
