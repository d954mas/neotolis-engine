#include "hash/nt_hash.h"

#include "core/nt_assert.h"

#include <string.h>

/* ---- xxHash official (single-header, inlined) ---- */
#define XXH_INLINE_ALL
#define XXH_NO_XXH3
#include "xxhash.h"

/* ---- Hash functions (xxHash backend) ---- */

_Static_assert(sizeof(nt_hash64_state_t) == sizeof(XXH64_state_t) && _Alignof(nt_hash64_state_t) >= _Alignof(XXH64_state_t), "nt_hash64_state_t must match XXH64_state_t");

nt_hash32_t nt_hash32(const void *data, uint32_t size) {
    NT_ASSERT(data != NULL);
    return (nt_hash32_t){XXH32(data, (size_t)size, 0)};
}

nt_hash64_t nt_hash64(const void *data, uint32_t size) {
    NT_ASSERT(data != NULL);
    return (nt_hash64_t){XXH64(data, (size_t)size, 0)};
}

void nt_hash64_init(nt_hash64_state_t *state) {
    NT_ASSERT(state != NULL);
    XXH64_state_t st;
    XXH64_reset(&st, 0);
    memcpy(state, &st, sizeof(st));
}

void nt_hash64_update(nt_hash64_state_t *state, const void *data, uint32_t size) {
    NT_ASSERT(state != NULL);
    NT_ASSERT(data != NULL || size == 0U);
    if (size == 0U) {
        return;
    }
    XXH64_state_t st;
    memcpy(&st, state, sizeof(st));
    XXH64_update(&st, data, (size_t)size);
    memcpy(state, &st, sizeof(st));
}

nt_hash64_t nt_hash64_finish(const nt_hash64_state_t *state) {
    NT_ASSERT(state != NULL);
    XXH64_state_t st;
    memcpy(&st, state, sizeof(st));
    return (nt_hash64_t){XXH64_digest(&st)};
}

/* ---- Label system ---- */

#if NT_HASH_LABELS

/* Debug label registry, one open-addressing table per hash width. The builder registers from several threads,
 * so every call takes one spinlock. A label is an exact heap copy that stays put until nt_hash_shutdown: a
 * pointer from nt_hash*_label outlives table growth. The first string registered for a hash stays. */

#include <stdatomic.h>
#include <stdlib.h>

typedef struct {
    uint64_t hash;
    char *label; /* NULL: free slot */
} label_entry_t;

typedef struct {
    label_entry_t *slots;
    uint32_t capacity; /* a power of two, at least twice count; 0 before the first label */
    uint32_t count;
} label_table_t;

static atomic_flag s_label_lock = ATOMIC_FLAG_INIT;
static label_table_t s_labels32;
static label_table_t s_labels64;

static void label_lock(void) {
    while (atomic_flag_test_and_set_explicit(&s_label_lock, memory_order_acquire)) {
        /* spin */
    }
}

static void label_unlock(void) { atomic_flag_clear_explicit(&s_label_lock, memory_order_release); }

/* The slot holding hash, or the free slot where it goes. */
static label_entry_t *label_slot(const label_table_t *t, uint64_t hash) {
    uint32_t i = (uint32_t)hash & (t->capacity - 1U);
    while (t->slots[i].label != NULL && t->slots[i].hash != hash) {
        i = (i + 1U) & (t->capacity - 1U);
    }
    return &t->slots[i];
}

static void label_grow(label_table_t *t) {
    const label_table_t old = *t;
    NT_ASSERT(old.capacity <= UINT32_MAX / 2U && "hash labels: table too large");
    t->capacity = old.capacity != 0 ? old.capacity * 2U : 256U;
    t->slots = (label_entry_t *)calloc(t->capacity, sizeof(*t->slots));
    NT_ASSERT(t->slots != NULL && "hash labels: out of memory");
    for (uint32_t i = 0; i < old.capacity; i++) {
        if (old.slots[i].label != NULL) {
            *label_slot(t, old.slots[i].hash) = old.slots[i];
        }
    }
    free(old.slots);
}

static void label_register(label_table_t *t, uint64_t hash, const char *label) {
    NT_ASSERT(label != NULL);
    label_lock();
    label_entry_t *slot = t->capacity != 0 ? label_slot(t, hash) : NULL;
    if (slot == NULL || slot->label == NULL) {
        if (t->count >= t->capacity / 2U) {
            label_grow(t);
            slot = label_slot(t, hash);
        }
        const size_t size = strlen(label) + 1U;
        slot->label = (char *)malloc(size);
        NT_ASSERT(slot->label != NULL && "hash labels: out of memory");
        memcpy(slot->label, label, size);
        slot->hash = hash;
        t->count++;
    }
    label_unlock();
}

static const char *label_find(const label_table_t *t, uint64_t hash) {
    label_lock();
    const char *label = t->capacity != 0 ? label_slot(t, hash)->label : NULL;
    label_unlock();
    return label;
}

static void label_free(label_table_t *t) {
    for (uint32_t i = 0; i < t->capacity; i++) {
        free(t->slots[i].label);
    }
    free(t->slots);
    *t = (label_table_t){0};
}

const char *nt_hash32_label(nt_hash32_t hash) { return label_find(&s_labels32, hash.value); }

const char *nt_hash64_label(nt_hash64_t hash) { return label_find(&s_labels64, hash.value); }

void nt_hash_shutdown(void) {
    label_lock();
    label_free(&s_labels32);
    label_free(&s_labels64);
    label_unlock();
}

#else /* NT_HASH_LABELS == 0 */

const char *nt_hash32_label(nt_hash32_t hash) {
    (void)hash;
    return NULL;
}

const char *nt_hash64_label(nt_hash64_t hash) {
    (void)hash;
    return NULL;
}

void nt_hash_shutdown(void) {}

#endif /* NT_HASH_LABELS */

/* ---- String helpers ---- */

nt_hash32_t nt_hash32_str(const char *s) {
    NT_ASSERT(s != NULL);
    nt_hash32_t h = nt_hash32((const void *)s, (uint32_t)strlen(s));
#if NT_HASH_LABELS
    label_register(&s_labels32, h.value, s);
#endif
    return h;
}

nt_hash64_t nt_hash64_str(const char *s) {
    NT_ASSERT(s != NULL);
    nt_hash64_t h = nt_hash64((const void *)s, (uint32_t)strlen(s));
#if NT_HASH_LABELS
    label_register(&s_labels64, h.value, s);
#endif
    return h;
}
