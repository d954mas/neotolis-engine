#include "test_helpers/nt_test_pack_io.h"

static uint8_t *s_file; /* NULL: a read fails */
static uint32_t s_file_size;

#ifdef NT_PLATFORM_WEB
#include "http/nt_http_internal.h"

bool nt_http_backend_init(void) { return true; }
void nt_http_backend_shutdown(void) {}
void nt_http_backend_update(void) {}
void nt_http_backend_cancel(uint16_t slot_index) { (void)slot_index; }

void nt_http_backend_request(uint16_t slot_index) {
    NtHttpSlot *slot = nt_http_get_slot(slot_index);
    slot->data = s_file;
    slot->size = s_file_size;
    slot->status = 200;
    slot->state = (uint8_t)(s_file != NULL ? NT_HTTP_STATE_DONE : NT_HTTP_STATE_FAILED);
    s_file = NULL;
}

static void io_init(void) { (void)nt_http_init(); }
#else
#include "fs/nt_fs_internal.h"

void nt_fs_backend_read(uint16_t slot_index, const char *path) {
    (void)path;
    NtFsSlot *slot = nt_fs_get_slot(slot_index);
    slot->data = s_file;
    slot->size = s_file_size;
    slot->state = (uint8_t)(s_file != NULL ? NT_FS_STATE_DONE : NT_FS_STATE_FAILED);
    s_file = NULL;
}

static void io_init(void) { (void)nt_fs_init(); }
#endif

nt_pack_t nt_test_open_pack(const char *path, uint8_t *blob, uint32_t size) {
    io_init(); /* the first call does it, the others change nothing */
    s_file = blob;
    s_file_size = size;
    const nt_pack_t pack = nt_resource_open(path);
    nt_resource_step();
    return pack;
}
