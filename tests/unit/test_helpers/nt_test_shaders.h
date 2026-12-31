#ifndef NT_TEST_SHADERS_H
#define NT_TEST_SHADERS_H

#include "graphics/nt_gfx.h"
#include "material/nt_material.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"
#include "test_helpers/nt_gfx_fake.h"

/* Two shaders under resource names, for a material, and their program, for the test to compare. */
typedef struct {
    nt_resource_t vs;
    nt_resource_t fs;
    nt_program_t program;
} nt_test_shaders_t;

/* The shader pair of a material desc: {NT_TEST_SHADERS(s), .depth_test = true}. */
#define NT_TEST_SHADERS(s) .vertex_shader = (s).vs, .fragment_shader = (s).fs

/* A name per handle, so two shaders never meet under one name. */
static inline nt_resource_t nt_test_shader_name(nt_shader_t shader) {
    const nt_resource_t name = nt_resource_declare((nt_hash64_t){0x7E57500000000000ULL | shader.id}, NT_ASSET_SHADER_CODE);
    nt_resource_bind(name, shader.id);
    return name;
}

/* The binds reach nt_resource_publication_epoch in the next nt_resource_step: follow it with nt_material_step. */
static inline nt_test_shaders_t nt_test_shaders(nt_shader_t vs, nt_shader_t fs) {
    return (nt_test_shaders_t){.vs = nt_test_shader_name(vs), .fs = nt_test_shader_name(fs), .program = nt_gfx_make_program(vs, fs, NULL)};
}

/* Fake backend only: a new pair whose program has exactly these active samplers. */
static inline nt_test_shaders_t nt_test_fake_shaders(const char *const *names, uint8_t count) {
    nt_gfx_fake_set_samplers(names, count);
    const nt_shader_t vs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_VERTEX, .source = "void main(){}"});
    const nt_shader_t fs = nt_gfx_make_shader(&(nt_shader_desc_t){.type = NT_SHADER_FRAGMENT, .source = "void main(){}"});
    return nt_test_shaders(vs, fs);
}

/* The materials on `names` take the program of `from`. */
static inline void nt_test_use_shaders(nt_test_shaders_t names, nt_test_shaders_t from) {
    nt_resource_bind(names.vs, nt_resource_get(from.vs));
    nt_resource_bind(names.fs, nt_resource_get(from.fs));
    nt_resource_step();
    nt_material_step();
}

#endif /* NT_TEST_SHADERS_H */
