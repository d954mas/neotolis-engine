#include "fs/nt_fs.h"

#include <stdio.h>
#include <stdlib.h>

uint8_t *nt_fs_read_file(const char *path, uint32_t *size) {
    *size = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    const long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    uint8_t *data = length > 0 && fseek(file, 0, SEEK_SET) == 0 ? (uint8_t *)malloc((size_t)length) : NULL;
    if (data != NULL && fread(data, 1, (size_t)length, file) == (size_t)length) {
        *size = (uint32_t)length;
    } else {
        free(data);
        data = NULL;
    }
    (void)fclose(file);
    return data;
}
