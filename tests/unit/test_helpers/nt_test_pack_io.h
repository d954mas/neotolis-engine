#ifndef NT_TEST_PACK_IO_H
#define NT_TEST_PACK_IO_H

#include "resource/nt_resource.h"

/* The target nt_test_pack_io replaces the I/O backend that nt_resource reads packs with. Its only file is the pack
 * being opened here: every other read fails. */

/* Opens a pack whose file holds `blob`, a malloc'd buffer it takes over, and takes the one step that reads it. */
nt_pack_t nt_test_open_pack(const char *path, uint8_t *blob, uint32_t size);

#endif /* NT_TEST_PACK_IO_H */
