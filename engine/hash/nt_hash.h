#ifndef NT_HASH_H
#define NT_HASH_H

#include <stdint.h>

#include "core/nt_types.h"

#ifndef NT_HASH_LABELS
#error "NT_HASH_LABELS must be defined by the nt_core target"
#endif

/* ---- Typed hash wrappers ---- */

typedef struct {
    uint32_t value;
} nt_hash32_t;

typedef struct {
    uint64_t value;
} nt_hash64_t;

/* Frees the label registry; every pointer nt_hash*_label returned dangles after it. No init: the registry starts
 * on the first label. */
void nt_hash_shutdown(void);

/* ---- Hash functions ---- */

nt_hash32_t nt_hash32(const void *data, uint32_t size);
nt_hash64_t nt_hash64(const void *data, uint32_t size);

/* Streaming 64-bit hash producing the same digest as one-shot nt_hash64 over the concatenated bytes. */
typedef struct {
    uint64_t opaque[11];
} nt_hash64_state_t;

void nt_hash64_init(nt_hash64_state_t *state);
void nt_hash64_update(nt_hash64_state_t *state, const void *data, uint32_t size);
nt_hash64_t nt_hash64_finish(const nt_hash64_state_t *state);

/* ---- Label API ---- */

/* The string an nt_hash*_str call hashed to this value (the first one); NULL when none or NT_HASH_LABELS is off. */
const char *nt_hash32_label(nt_hash32_t hash);
const char *nt_hash64_label(nt_hash64_t hash);

/* ---- String helpers ---- */

nt_hash32_t nt_hash32_str(const char *s);
nt_hash64_t nt_hash64_str(const char *s);

#endif /* NT_HASH_H */
