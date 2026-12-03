#include "nt_skin_native_fixture.h"

#include "nt_mesh_format.h"
#include "nt_pack_format.h"
#include "nt_vertex_locations.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint16_t k_quad_indices[6] = {0, 1, 2, 0, 2, 3};

static bool read_text(const char *path, char **out_text) {
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
        if (file != NULL) {
            (void)fclose(file);
        }
        return false;
    }
    const long end = ftell(file);
    if (end < 0 || fseek(file, 0, SEEK_SET) != 0) {
        (void)fclose(file);
        return false;
    }
    const size_t size = (size_t)end;
    char *text = (char *)malloc(size + 1U);
    if (text == NULL) {
        (void)fclose(file);
        return false;
    }
    const bool ok = fread(text, 1, size, file) == size;
    (void)fclose(file);
    if (!ok) {
        free(text);
        return false;
    }
    text[size] = '\0';
    *out_text = text;
    return true;
}

/* Stands in for the builder's virtual include: every "nt/locations.glsl" line becomes blanks and
 * NT_LOCATIONS_GLSL goes first. Takes ownership of source. */
static char *expand_locations(char *source) {
    static const char include[] = "#include \"" NT_LOCATIONS_GLSL_INCLUDE "\"";
    for (char *at = strstr(source, include); at != NULL; at = strstr(at, include)) {
        memset(at, ' ', sizeof(include) - 1U);
    }
    const size_t head = sizeof(NT_LOCATIONS_GLSL) - 1U;
    const size_t body = strlen(source);
    char *expanded = (char *)malloc(head + body + 1U);
    if (expanded != NULL) {
        memcpy(expanded, NT_LOCATIONS_GLSL, head);
        memcpy(expanded + head, source, body + 1U);
    }
    free(source);
    return expanded;
}

static bool compose_skin_vertex_source(char **out_source) {
    static const char marker[] = "#include \"../../assets/shaders/common/skin.glsl\"";
    static const char pragma[] = "#pragma once";
    char *fixture = NULL;
    char *skin = NULL;
    if (!read_text("tests/fixtures/skinned_mesh_renderer_native.vert", &fixture) || !read_text("assets/shaders/common/skin.glsl", &skin)) {
        free(fixture);
        free(skin);
        return false;
    }
    const char *insert = strstr(fixture, marker);
    const char *line_end = strchr(skin, '\n');
    const bool valid = insert != NULL && strstr(insert + sizeof(marker) - 1U, marker) == NULL && strncmp(skin, pragma, sizeof(pragma) - 1U) == 0 && line_end != NULL;
    if (!valid) {
        free(fixture);
        free(skin);
        return false;
    }
    const char *body = line_end + 1;
    const size_t prefix_size = (size_t)(insert - fixture);
    const size_t suffix_size = strlen(insert + sizeof(marker) - 1U);
    const size_t body_size = strlen(body);
    char *combined = (char *)malloc(prefix_size + body_size + suffix_size + 1U);
    if (combined == NULL) {
        free(fixture);
        free(skin);
        return false;
    }
    memcpy(combined, fixture, prefix_size);
    /* The suffix copy below writes the only terminator after the inserted body. */
    // NOLINTNEXTLINE(bugprone-not-null-terminated-result)
    memcpy(combined + prefix_size, body, body_size);
    memcpy(combined + prefix_size + body_size, insert + sizeof(marker) - 1U, suffix_size + 1U);
    free(fixture);
    free(skin);
    *out_source = expand_locations(combined);
    return *out_source != NULL;
}

bool nt_skin_native_load_sources(char **out_skin_vs, char **out_ref_vs, char **out_fs) {
    char *skin = NULL;
    char *ref = NULL;
    char *fs = NULL;
    bool ok = compose_skin_vertex_source(&skin) && read_text("tests/fixtures/skinned_mesh_renderer_reference_native.vert", &ref) && read_text("tests/fixtures/skinned_mesh_renderer_native.frag", &fs);
    if (ok) {
        ref = expand_locations(ref);
        ok = ref != NULL;
    }
    if (!ok) {
        free(skin);
        free(ref);
        free(fs);
        *out_skin_vs = NULL;
        *out_ref_vs = NULL;
        *out_fs = NULL;
        return false;
    }
    *out_skin_vs = skin;
    *out_ref_vs = ref;
    *out_fs = fs;
    return true;
}

nt_mesh_t nt_skin_native_make_mesh(const nt_skin_native_vertex_t vertices[NT_SKIN_NATIVE_VERTEX_COUNT]) {
    enum { STREAM_COUNT = 5, VERTEX_BYTES = NT_SKIN_NATIVE_VERTEX_COUNT * (int)sizeof(nt_skin_native_vertex_t), INDEX_BYTES = (int)sizeof(k_quad_indices) };
    uint8_t blob[sizeof(NtMeshAssetHeader) + (STREAM_COUNT * sizeof(NtStreamDesc)) + VERTEX_BYTES + INDEX_BYTES];
    memset(blob, 0, sizeof(blob));
    NtMeshAssetHeader *header = (NtMeshAssetHeader *)(void *)blob;
    header->magic = NT_MESH_MAGIC;
    header->version = NT_MESH_VERSION;
    header->stream_count = STREAM_COUNT;
    header->index_type = 1;
    header->vertex_count = NT_SKIN_NATIVE_VERTEX_COUNT;
    header->index_count = 6;
    header->vertex_data_size = VERTEX_BYTES;
    header->index_data_size = INDEX_BYTES;

    NtStreamDesc *streams = (NtStreamDesc *)(void *)(blob + sizeof(*header));
    streams[0] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_POSITION};
    streams[1] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 3, .location = NT_LOC_NORMAL};
    streams[2] = (NtStreamDesc){.type = NT_STREAM_FLOAT32, .count = 4, .location = NT_LOC_TANGENT};
    streams[3] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .location = NT_LOC_JOINTS};
    streams[4] = (NtStreamDesc){.type = NT_STREAM_UINT8, .count = 4, .normalized = 1, .location = NT_LOC_WEIGHTS};
    uint8_t *vertex_bytes = blob + sizeof(*header) + (STREAM_COUNT * sizeof(*streams));
    memcpy(vertex_bytes, vertices, VERTEX_BYTES);
    memcpy(vertex_bytes + VERTEX_BYTES, k_quad_indices, INDEX_BYTES);
    return (nt_mesh_t){.id = nt_gfx_activate_mesh(blob, sizeof(blob))};
}
