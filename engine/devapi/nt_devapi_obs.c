#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "core/nt_assert.h"
#include "core/nt_core.h"
#include "devapi/nt_devapi_internal.h"
#include "entity/nt_entity.h"
#include "hash/nt_hash.h"
#include "introspect/nt_introspect.h"
#include "log/nt_log_ring.h"
#include "material/nt_material.h" /* NT_REF_MATERIAL label resolution in j_ref */
#include "metrics/nt_metrics.h"
#include "nt_pack_format.h"
#include "resource/nt_resource.h"

/* Observability command group (log / perf / entity / resource): every command is an IMMEDIATE read,
   never deferred. Bot input is range/type-checked -> bad_params; only host-call invariants assert. */

/* Pagination cap shared by entity.list / resource.list: oversized `limit` -> huge payload DoS. */
#ifndef NT_DEVAPI_OBS_LIMIT_MAX
#define NT_DEVAPI_OBS_LIMIT_MAX 512
#endif

// #region log.*
/* nt_log_level_t token mapping (stable JSON, not the numeric enum). */
static const char *log_level_token(nt_log_level_t level) {
    switch (level) {
    case NT_LOG_LEVEL_INFO:
        return "info";
    case NT_LOG_LEVEL_WARN:
        return "warn";
    case NT_LOG_LEVEL_ERROR:
        return "error";
    default:
        return "info";
    }
}

/* Parse an optional {level} string into a min_level filter. NT_LOG_LEVEL_INFO (0) is the ring's
   "no filter" sentinel (nt_log_ring_tail returns level >= min_level), so an absent param maps to it. */
static bool parse_level(const cJSON *jlevel, nt_log_level_t *out, nt_devapi_error *err) {
    if (jlevel == NULL) {
        *out = NT_LOG_LEVEL_INFO;
        return true;
    }
    if (!cJSON_IsString(jlevel) || jlevel->valuestring == NULL) {
        return nt_devapi_fail(err, "log.tail: level must be a string");
    }
    const char *s = jlevel->valuestring;
    if (strcmp(s, "info") == 0) {
        *out = NT_LOG_LEVEL_INFO;
    } else if (strcmp(s, "warn") == 0) {
        *out = NT_LOG_LEVEL_WARN;
    } else if (strcmp(s, "error") == 0) {
        *out = NT_LOG_LEVEL_ERROR;
    } else {
        return nt_devapi_fail(err, "log.tail: level must be one of info/warn/error");
    }
    return true;
}

/* Parse the optional {n} count into [0, NT_LOG_RING_DEPTH]; absent -> full ring depth.
   Out of range / wrong type -> bad_params. */
static bool parse_tail_n(const cJSON *jn, uint16_t *out, nt_devapi_error *err) {
    if (jn == NULL) {
        *out = NT_LOG_RING_DEPTH;
        return true;
    }
    return nt_devapi_parse_u16_param_exact(jn, NT_LOG_RING_DEPTH, err, "log.tail: n must be an integer in [0, NT_LOG_RING_DEPTH]", out);
}

static void add_log_entries(cJSON *result, const nt_log_ring_entry_t *tail, uint16_t got) {
    cJSON *arr = cJSON_AddArrayToObject(result, "entries");
    NT_ASSERT(arr != NULL);
    for (uint16_t i = 0; i < got; i++) {
        cJSON *e = cJSON_CreateObject();
        NT_ASSERT(e != NULL);
        devapi_add_string(e, "level", log_level_token(tail[i].level));
        devapi_add_string(e, "domain", tail[i].domain);
        devapi_add_string(e, "msg", tail[i].msg);
        cJSON_bool added = cJSON_AddItemToArray(arr, e);
        NT_ASSERT(added);
        (void)added;
    }
}

/* log.tail{n?, level?}: newest-first {level,domain,msg} entries, up to n, optionally filtered by
   min level. Reads the dev-only nt_log_ring. n out of range / level unknown -> bad_params. */
static bool cmd_log_tail(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    uint16_t n = NT_LOG_RING_DEPTH;
    if (!parse_tail_n(cJSON_GetObjectItemCaseSensitive(params, "n"), &n, err)) {
        return false;
    }
    nt_log_level_t min_level = NT_LOG_LEVEL_INFO;
    if (!parse_level(cJSON_GetObjectItemCaseSensitive(params, "level"), &min_level, err)) {
        return false;
    }

    /* Static (no heap) is safe only because dispatch is single-threaded and non-re-entrant:
       an obs handler must never recurse into nt_devapi_submit or this buffer is clobbered mid-serialize. */
    static nt_log_ring_entry_t s_tail[NT_LOG_RING_DEPTH];
    uint16_t got = nt_log_ring_tail(n, min_level, s_tail);
    add_log_entries(result, s_tail, got);
    return true;
}
// #endregion

// #region perf.*
/* perf.snapshot: immediate last-frame view (not the window). */
static bool cmd_perf_snapshot(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_metrics_frame_t last;
    nt_metrics_last(&last);
    devapi_add_number(result, "fps", (double)nt_metrics_fps());
    /* frame_ms is the real last frame time, distinct from cpu_ms. The host pushes <= 0 (or a
       non-finite) on the first frame (no dt yet); emit null then, mirroring gpu_ms. */
    if (isfinite(last.frame_ms) && last.frame_ms > 0.0F) {
        devapi_add_number(result, "frame_ms", (double)last.frame_ms);
    } else {
        devapi_add_null(result, "frame_ms");
    }
    devapi_add_number(result, "cpu_ms", (double)last.cpu_ms);
    if (last.gpu_ms < 0.0F) {
        devapi_add_null(result, "gpu_ms");
    } else {
        devapi_add_number(result, "gpu_ms", (double)last.gpu_ms);
    }
    devapi_add_number(result, "draw_calls", (double)last.draw_calls);

    /* nt_metrics keeps the exact uint64, but cJSON numbers are IEEE-754 doubles, so a counter above
       2^53 loses its low bits on the wire — a JSON number-format limit, not a store defect. */
    cJSON *uc = cJSON_AddObjectToObject(result, "user_counters");
    NT_ASSERT(uc != NULL);
    uint16_t un = nt_metrics_user_count();
    for (uint16_t i = 0; i < un; i++) {
        const char *name = NULL;
        uint64_t u = 0;
        double f = 0.0;
        bool is_float = false;
        nt_metrics_user_get(i, &name, &u, &f, &is_float);
        if (name != NULL) {
            devapi_add_number(uc, name, is_float ? f : (double)u);
        }
    }
    return true;
}

/* Fixed-channel name table: maps the {channels} filter token to the nt_metrics enum. The order is
   the enum order so perf.stats with no filter emits all channels in a stable order. */
static const char *const k_channel_names[NT_METRICS_CHANNEL_COUNT] = {
    "frame_ms", "cpu_ms", "gpu_ms", "draw_calls", "mem_used", "scratch_hwm", "scratch_used", "pool_occupancy",
};

/* Serialize one channel's windowed aggregates. Empty window (samples==0) emits null aggregates
   schema: {samples:0, avg:null, ...}. */
static void add_channel_stats(cJSON *parent, const char *name, const nt_metrics_stats_t *st) {
    cJSON *o = cJSON_AddObjectToObject(parent, name);
    NT_ASSERT(o != NULL);
    devapi_add_number(o, "samples", (double)st->samples);
    if (st->samples == 0U) {
        devapi_add_null(o, "avg");
        devapi_add_null(o, "min");
        devapi_add_null(o, "max");
        devapi_add_null(o, "median");
        devapi_add_null(o, "p95");
        devapi_add_null(o, "p99");
        devapi_add_null(o, "p99_9");
        return;
    }
    devapi_add_number(o, "avg", st->avg);
    devapi_add_number(o, "min", st->min);
    devapi_add_number(o, "max", st->max);
    devapi_add_number(o, "median", st->median);
    devapi_add_number(o, "p95", st->p95);
    devapi_add_number(o, "p99", st->p99);
    devapi_add_number(o, "p99_9", st->p99_9);
}

/* perf.stats{channels?, budget_ms?}: windowed aggregates from nt_metrics (NOT the last-frame snapshot).
   Per requested (or all) fixed channels + user channels + fps-lows + over_budget_pct. Unknown
   channel / bad budget_ms -> bad_params (never assert). */
// NOLINTNEXTLINE(readability-function-cognitive-complexity)
static bool cmd_perf_stats(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {

    /* Optional explicit channel filter; absent -> all fixed channels. */
    const cJSON *jchannels = cJSON_GetObjectItemCaseSensitive(params, "channels");
    bool want[NT_METRICS_CHANNEL_COUNT];
    if (jchannels == NULL) {
        for (int i = 0; i < NT_METRICS_CHANNEL_COUNT; i++) {
            want[i] = true;
        }
    } else {
        if (!cJSON_IsArray(jchannels)) {
            return nt_devapi_fail(err, "perf.stats: channels must be an array of channel-name strings");
        }
        for (int i = 0; i < NT_METRICS_CHANNEL_COUNT; i++) {
            want[i] = false;
        }
        const cJSON *jc = NULL;
        cJSON_ArrayForEach(jc, jchannels) {
            if (!cJSON_IsString(jc) || jc->valuestring == NULL) {
                return nt_devapi_fail(err, "perf.stats: channels must be strings");
            }
            int found = -1;
            for (int i = 0; i < NT_METRICS_CHANNEL_COUNT; i++) {
                if (strcmp(jc->valuestring, k_channel_names[i]) == 0) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                return nt_devapi_fail(err, "perf.stats: unknown channel (valid: frame_ms, cpu_ms, gpu_ms, draw_calls, mem_used, scratch_hwm, scratch_used, pool_occupancy)");
            }
            want[found] = true;
        }
    }

    /* Optional over-budget threshold; default 16.67ms (60fps frame). */
    double budget_ms = 1000.0 / 60.0;
    const cJSON *jbudget = cJSON_GetObjectItemCaseSensitive(params, "budget_ms");
    if (jbudget != NULL) {
        if (!cJSON_IsNumber(jbudget)) {
            return nt_devapi_fail(err, "perf.stats: budget_ms must be a number");
        }
        budget_ms = jbudget->valuedouble;
        if (!isfinite(budget_ms) || budget_ms <= 0.0) {
            return nt_devapi_fail(err, "perf.stats: budget_ms must be finite and > 0");
        }
    }

    cJSON *channels = cJSON_AddObjectToObject(result, "channels");
    NT_ASSERT(channels != NULL);
    for (int i = 0; i < NT_METRICS_CHANNEL_COUNT; i++) {
        if (!want[i]) {
            continue;
        }
        nt_metrics_stats_t st;
        nt_metrics_channel_stats((nt_metrics_channel_t)i, &st);
        add_channel_stats(channels, k_channel_names[i], &st);
    }

    /* User channels are always emitted (no fixed-name filter applies to them). */
    cJSON *user = cJSON_AddObjectToObject(result, "user_channels");
    NT_ASSERT(user != NULL);
    uint16_t un = nt_metrics_user_count();
    for (uint16_t i = 0; i < un; i++) {
        const char *name = nt_metrics_user_name(i);
        if (name == NULL) {
            continue;
        }
        nt_metrics_stats_t st;
        nt_metrics_user_stats(i, &st);
        add_channel_stats(user, name, &st);
    }

    devapi_add_number(result, "fps_low_1pct", nt_metrics_fps_low_1pct());
    devapi_add_number(result, "fps_low_01pct", nt_metrics_fps_low_01pct());
    devapi_add_number(result, "over_budget_pct", nt_metrics_over_budget_pct(budget_ms));
    devapi_add_number(result, "budget_ms", budget_ms);
    return true;
}

/* perf.reset: clear the metrics window without tearing down state. */
static bool cmd_perf_reset(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    nt_metrics_reset();
    devapi_add_bool(result, "reset", true);
    return true;
}
// #endregion

// #region pagination
/* Resolve optional {offset, limit} against `total`. limit is capped at NT_DEVAPI_OBS_LIMIT_MAX.
   Bad offset/limit -> bad_params. On success out_begin..out_end bound the page
   into [0, total]. */
static bool resolve_page(const cJSON *params, uint32_t total, const char *who, uint32_t *out_begin, uint32_t *out_end, nt_devapi_error *err) {
    uint32_t offset = 0;
    const cJSON *jo = cJSON_GetObjectItemCaseSensitive(params, "offset");
    if (jo != NULL && !nt_devapi_parse_u32_param_exact(jo, UINT32_MAX, err, who, &offset)) {
        return false;
    }
    uint32_t limit = NT_DEVAPI_OBS_LIMIT_MAX;
    const cJSON *jl = cJSON_GetObjectItemCaseSensitive(params, "limit");
    if (jl != NULL) {
        if (!nt_devapi_parse_u32_param_exact(jl, UINT32_MAX, err, who, &limit)) {
            return false;
        }
        if (limit > NT_DEVAPI_OBS_LIMIT_MAX) {
            limit = NT_DEVAPI_OBS_LIMIT_MAX; /* clamp, not reject — bot pages via total */
        }
    }
    uint32_t begin = offset < total ? offset : total;
    uint32_t end = begin + limit;
    if (end > total) {
        end = total;
    }
    *out_begin = begin;
    *out_end = end;
    return true;
}
// #endregion

// #region entity.*
/* JSON sink for nt_entity_introspect: renders the walk into a cJSON object tree. `stack` holds the
   current container — begin_group pushes a child, end_group pops; seeded at depth 1 with the entity
   object so a component group never pops past it. */
typedef struct {
    nt_introspect_sink base;
    cJSON *stack[NT_INTROSPECT_MAX_DEPTH];
    uint8_t depth;
} obs_json_sink;

static cJSON *json_top(obs_json_sink *j) { return j->stack[j->depth - 1]; }

static void j_begin_group(nt_introspect_sink *s, const char *key) {
    obs_json_sink *j = (obs_json_sink *)s;
    NT_ASSERT(j->depth < NT_INTROSPECT_MAX_DEPTH && "nt_introspect: begin_group past NT_INTROSPECT_MAX_DEPTH");
    cJSON *child = cJSON_AddObjectToObject(json_top(j), key);
    NT_ASSERT(child != NULL);
    j->stack[j->depth++] = child;
}
static void j_end_group(nt_introspect_sink *s) {
    obs_json_sink *j = (obs_json_sink *)s;
    NT_ASSERT(j->depth > 1); /* never pop the seed entity object */
    j->depth--;
}
static void j_f32(nt_introspect_sink *s, const char *key, float v) { devapi_add_number(json_top((obs_json_sink *)s), key, (double)v); }
static void j_i64(nt_introspect_sink *s, const char *key, int64_t v) { devapi_add_number(json_top((obs_json_sink *)s), key, (double)v); }
static void j_u64(nt_introspect_sink *s, const char *key, uint64_t v) { devapi_add_number(json_top((obs_json_sink *)s), key, (double)v); }
/* 64-bit opaque id as a 0x-hex string: a JSON number is a double, so an id above 2^53 loses its low
   bits (mirrors j_ref/resource_id). */
static void j_u64_hex(nt_introspect_sink *s, const char *key, uint64_t v) {
    char hex[19];
    (void)snprintf(hex, sizeof(hex), "0x%016" PRIx64, v);
    devapi_add_string(json_top((obs_json_sink *)s), key, hex);
}
static void j_bool(nt_introspect_sink *s, const char *key, bool v) { devapi_add_bool(json_top((obs_json_sink *)s), key, v); }

static void j_floats(nt_introspect_sink *s, const char *key, const float *v, int count) {
    obs_json_sink *j = (obs_json_sink *)s;
    NT_ASSERT(v != NULL); /* describe() boundary: a present component's accessor never returns NULL */
    cJSON *arr = cJSON_AddArrayToObject(json_top(j), key);
    NT_ASSERT(arr != NULL);
    for (int i = 0; i < count; i++) {
        cJSON_bool added = cJSON_AddItemToArray(arr, cJSON_CreateNumber((double)v[i]));
        NT_ASSERT(added);
        (void)added;
    }
}
static void j_str(nt_introspect_sink *s, const char *key, const char *v) { devapi_add_string(json_top((obs_json_sink *)s), key, v != NULL ? v : ""); }
static void j_enum(nt_introspect_sink *s, const char *key, const char *token) { devapi_add_string(json_top((obs_json_sink *)s), key, token != NULL ? token : ""); }

/* A ref is a typed id token, never expanded inline: {"ref":"<kind>","id":"0x..."}. Hex string id
   keeps the full 64 bits exact (a cJSON number is a double). */
static void j_ref(nt_introspect_sink *s, const char *key, nt_ref_kind_t kind, uint64_t id) {
    obs_json_sink *j = (obs_json_sink *)s;
    cJSON *ref = cJSON_AddObjectToObject(json_top(j), key);
    NT_ASSERT(ref != NULL);
    devapi_add_string(ref, "ref", nt_introspect_ref_kind_name(kind));
    char hex[19];
    (void)snprintf(hex, sizeof(hex), "0x%" PRIx64, id);
    devapi_add_string(ref, "id", hex);
    /* Resolve the material handle to its create-time label here — nt_material is already linked in the
       obs sink, so material_comp can stay a bare handle emitter. */
    if (kind == NT_REF_MATERIAL) {
        nt_material_t mat = {.id = (uint32_t)id};
        if (nt_material_valid(mat)) {
            devapi_add_string(ref, "label", nt_material_get_info(mat)->label);
        }
    }
}

/* The id as a 0x-hex string (a JSON number is a double and loses the low bits), and its text in "name" when
   nt_hash keeps labels. */
static void add_hash(cJSON *o, const char *key, nt_hash64_t id) {
    char hex[19]; /* "0x" + 16 hex + NUL */
    (void)snprintf(hex, sizeof(hex), "0x%016" PRIx64, id.value);
    devapi_add_string(o, key, hex);
    const char *label = nt_hash64_label(id);
    if (label != NULL) {
        devapi_add_string(o, "name", label);
    }
}

/* Resolving asset sink: a runtime handle -> the first declared name that shows it, written flat into the
   component's own group. The resource/hash deps live HERE (devapi already links them), so resource-backed
   components stay decoupled. */
static void j_asset(nt_introspect_sink *s, uint8_t asset_type, uint32_t handle) {
    cJSON *o = json_top((obs_json_sink *)s);
    devapi_add_number(o, "handle", (double)handle);
    nt_resource_name_info_t info;
    uint32_t cursor = 0;
    while (handle != 0 && nt_resource_next_name(&cursor, &info)) {
        if (info.type == asset_type && info.runtime_handle == handle) {
            add_hash(o, "resource", info.name);
            return;
        }
    }
}

static void obs_json_sink_init(obs_json_sink *j, cJSON *root) {
    j->base = (nt_introspect_sink){
        .begin_group = j_begin_group,
        .end_group = j_end_group,
        .field_f32 = j_f32,
        .field_i64 = j_i64,
        .field_u64 = j_u64,
        .field_u64_hex = j_u64_hex,
        .field_bool = j_bool,
        .field_floats = j_floats,
        .field_str = j_str,
        .field_enum = j_enum,
        .field_ref = j_ref,
        .field_asset = j_asset,
    };
    j->stack[0] = root;
    j->depth = 1;
}

/* Serialize one entity (core fields + each present component as a named group) into the entities
   array via the generic introspection walk — no component-specific code here. Pass 2 only reaches
   proven-live slots, so the live shape carries no `alive` field: every entry is live by construction. */
static void add_entity_entry(cJSON *arr, nt_entity_t e) {
    cJSON *o = cJSON_CreateObject();
    NT_ASSERT(o != NULL);
    obs_json_sink sink;
    obs_json_sink_init(&sink, o);
    nt_entity_introspect(e, &sink.base);

    cJSON_bool added = cJSON_AddItemToArray(arr, o);
    NT_ASSERT(added);
    (void)added;
}

/* Per-clause term cap: bounds the stack id arrays + a DoS ceiling on filter size. Override with -D. */
#ifndef NT_DEVAPI_QUERY_MAX_TERMS
#define NT_DEVAPI_QUERY_MAX_TERMS 16
#endif
/* n_all/n_any/n_none are uint8_t, so the cap must fit in uint8_t (else the counter wraps past it). */
_Static_assert(NT_DEVAPI_QUERY_MAX_TERMS > 0 && NT_DEVAPI_QUERY_MAX_TERMS <= UINT8_MAX, "NT_DEVAPI_QUERY_MAX_TERMS must be in (0, UINT8_MAX]");

/* Component-set filter: an entity passes if it has EVERY `all`, at least ONE `any` (when any present),
   and NONE of `none`. Component ids resolved once from names (never matched by string per entity). */
typedef struct {
    nt_comp_id_t all[NT_DEVAPI_QUERY_MAX_TERMS];
    nt_comp_id_t any[NT_DEVAPI_QUERY_MAX_TERMS];
    nt_comp_id_t none[NT_DEVAPI_QUERY_MAX_TERMS];
    uint8_t n_all, n_any, n_none;
} entity_filter;

/* Resolve a JSON array of component-name strings, APPENDING their ids to `ids` (count in *n). Unknown
   name / non-string element / over the per-clause cap -> bad_params. A NULL/absent clause is empty. */
static bool append_filter_terms(const cJSON *arr, nt_comp_id_t *ids, uint8_t *n, nt_devapi_error *err) {
    if (arr == NULL) {
        return true;
    }
    if (!cJSON_IsArray(arr)) {
        return nt_devapi_fail(err, "entity.list: all/any/none must be arrays of component names");
    }
    const cJSON *el = NULL;
    cJSON_ArrayForEach(el, arr) {
        if (*n >= NT_DEVAPI_QUERY_MAX_TERMS) {
            return nt_devapi_fail(err, "entity.list: too many filter terms");
        }
        if (!cJSON_IsString(el) || el->valuestring == NULL) {
            return nt_devapi_fail(err, "entity.list: filter terms must be component-name strings");
        }
        nt_comp_id_t id = nt_entity_storage_find(el->valuestring);
        if (id == NT_COMP_ID_INVALID) {
            return nt_devapi_fail(err, "entity.list: unknown component in filter");
        }
        ids[(*n)++] = id;
    }
    return true;
}

/* Parse {component?, all?, any?, none?} into resolved ids. `component:"x"` is sugar for all:["x"]. */
static bool parse_entity_filter(const cJSON *params, entity_filter *f, nt_devapi_error *err) {
    f->n_all = 0;
    f->n_any = 0;
    f->n_none = 0;
    const cJSON *jcomp = cJSON_GetObjectItemCaseSensitive(params, "component");
    if (jcomp != NULL) {
        if (!cJSON_IsString(jcomp) || jcomp->valuestring == NULL) {
            return nt_devapi_fail(err, "entity.list: component must be a string");
        }
        nt_comp_id_t id = nt_entity_storage_find(jcomp->valuestring);
        if (id == NT_COMP_ID_INVALID) {
            return nt_devapi_fail(err, "entity.list: unknown component");
        }
        f->all[f->n_all++] = id;
    }
    return append_filter_terms(cJSON_GetObjectItemCaseSensitive(params, "all"), f->all, &f->n_all, err) &&
           append_filter_terms(cJSON_GetObjectItemCaseSensitive(params, "any"), f->any, &f->n_any, err) &&
           append_filter_terms(cJSON_GetObjectItemCaseSensitive(params, "none"), f->none, &f->n_none, err);
}

static bool entity_passes(nt_entity_t e, const entity_filter *f) {
    for (uint8_t i = 0; i < f->n_all; i++) {
        if (!nt_entity_has_comp(e, f->all[i])) {
            return false;
        }
    }
    if (f->n_any > 0) {
        bool found = false;
        for (uint8_t i = 0; i < f->n_any && !found; i++) {
            found = nt_entity_has_comp(e, f->any[i]);
        }
        if (!found) {
            return false;
        }
    }
    for (uint8_t i = 0; i < f->n_none; i++) {
        if (nt_entity_has_comp(e, f->none[i])) {
            return false;
        }
    }
    return true;
}

/* True if the live slot at `idx` (1..nt_entity_max()) exists and passes the filter; writes the handle
   to *out. False for a dead slot or a filtered-out entity. */
static bool entity_slot_matches(uint16_t idx, const entity_filter *f, nt_entity_t *out) {
    nt_entity_t e = nt_entity_at_index(idx);
    if (e.id == NT_ENTITY_INVALID.id) {
        return false;
    }
    if (!entity_passes(e, f)) {
        return false;
    }
    *out = e;
    return true;
}

/* entity.list{offset?, limit?, component?, all?, any?, none?} -> live entities (core fields + each
   present component as a named group; no world matrix). Filter: has every `all` + at least one `any`
   + none of `none`; `component:"x"` is sugar for all:["x"]. Unknown component / bad offset/limit ->
   bad_params. */
static bool cmd_entity_list(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    entity_filter f;
    if (!parse_entity_filter(params, &f, err)) {
        return false;
    }

    uint16_t emax = nt_entity_max();

    /* Pass 1: honest count of all matching live entities (no working buffer, no cap).
       uint32_t counter: emax may be UINT16_MAX, so a uint16_t idx would wrap past it and never end. */
    uint32_t total = 0;
    for (uint32_t idx = 1; idx <= emax; idx++) {
        nt_entity_t e;
        if (entity_slot_matches((uint16_t)idx, &f, &e)) {
            total++;
        }
    }

    uint32_t begin = 0;
    uint32_t end = 0;
    if (!resolve_page(params, total, "entity.list: offset/limit must be integers in [0, UINT32_MAX]", &begin, &end, err)) {
        return false;
    }

    devapi_add_number(result, "total", (double)total);
    cJSON *arr = cJSON_AddArrayToObject(result, "entities");
    NT_ASSERT(arr != NULL);

    /* Pass 2: emit only entities whose running matched-index falls in [begin, end). */
    uint32_t matched = 0;
    for (uint32_t idx = 1; idx <= emax; idx++) {
        nt_entity_t e;
        if (!entity_slot_matches((uint16_t)idx, &f, &e)) {
            continue;
        }
        if (matched >= begin && matched < end) {
            add_entity_entry(arr, e);
        }
        matched++;
    }
    return true;
}
// #endregion

// #region resource.*
/* Stable JSON tokens. */
static const char *const k_pack_states[] = {
    [NT_PACK_STATE_NONE] = "none",
    [NT_PACK_STATE_LOADING] = "loading",
    [NT_PACK_STATE_READY] = "ready",
    [NT_PACK_STATE_FAILED] = "failed",
};
static const char *const k_asset_states[] = {
    [NT_ASSET_STATE_NONE] = "none",
    [NT_ASSET_STATE_REGISTERED] = "registered",
    [NT_ASSET_STATE_FAILED] = "failed",
    [NT_ASSET_STATE_READY] = "ready",
};
/* FONT and ATLAS_PAGE entries are never put under a name. */
static const char *const k_asset_types[] = {
    [NT_ASSET_MESH] = "mesh",   [NT_ASSET_TEXTURE] = "texture",   [NT_ASSET_SHADER_CODE] = "shader_code",   [NT_ASSET_BLOB] = "blob",
    [NT_ASSET_ATLAS] = "atlas", [NT_ASSET_SKELETON] = "skeleton", [NT_ASSET_SKIN_BINDING] = "skin_binding", [NT_ASSET_CLIP] = "clip",
};

static cJSON *add_array_object(cJSON *array) {
    cJSON *o = cJSON_CreateObject();
    NT_ASSERT(o != NULL);
    cJSON_bool added = cJSON_AddItemToArray(array, o);
    NT_ASSERT(added);
    (void)added;
    return o;
}

static void add_source(cJSON *o, const char *key, nt_resource_source_t source) {
    if (source.pack.id == 0) {
        devapi_add_null(o, key);
        return;
    }
    cJSON *s = cJSON_AddObjectToObject(o, key);
    NT_ASSERT(s != NULL);
    devapi_add_number(s, "pack", (double)source.pack.id);
    add_hash(s, "entry", source.entry);
}

/* resource.list{offset?, limit?}: every pack, and declared names paginated with `total`. */
static bool cmd_resource_list(const cJSON *params, cJSON *result, nt_devapi_error *err, void *ud) {
    (void)ud;
    nt_resource_name_info_t info;
    uint32_t total = 0;
    while (nt_resource_next_name(&total, &info)) {
    }
    uint32_t begin = 0;
    uint32_t end = 0;
    if (!resolve_page(params, total, "resource.list: offset/limit must be integers in [0, UINT32_MAX]", &begin, &end, err)) {
        return false;
    }

    cJSON *packs = cJSON_AddArrayToObject(result, "packs");
    NT_ASSERT(packs != NULL);
    nt_resource_pack_info_t pack;
    for (uint32_t cursor = 0; nt_resource_next_pack(&cursor, &pack);) {
        cJSON *o = add_array_object(packs);
        devapi_add_number(o, "id", (double)pack.pack.id);
        devapi_add_string(o, "path", pack.path);
        devapi_add_string(o, "state", k_pack_states[pack.state]);
        devapi_add_bool(o, "closed", pack.closed);
        devapi_add_number(o, "entry_count", (double)pack.entry_count);
        devapi_add_number(o, "resident_bytes", (double)pack.resident_bytes);
    }

    devapi_add_number(result, "total", (double)total);
    cJSON *names = cJSON_AddArrayToObject(result, "names");
    NT_ASSERT(names != NULL);
    for (uint32_t cursor = begin; cursor < end && nt_resource_next_name(&cursor, &info);) {
        cJSON *o = add_array_object(names);
        add_hash(o, "resource", info.name);
        devapi_add_string(o, "type", k_asset_types[info.type]);
        devapi_add_string(o, "state", k_asset_states[info.state]);
        devapi_add_number(o, "handle", (double)info.runtime_handle);
        add_source(o, "current", info.current);
        add_source(o, "pending", info.pending);
    }
    return true;
}
// #endregion

static const nt_devapi_command k_obs_cmds[] = {
    {
        .method = "log.tail",
        .summary = "newest-first log entries from the dev ring, optionally filtered by min level",
        .params_shape = "{n?:number, level?:string}",
        .result_shape = "{entries:[{level:string,domain:string,msg:string}]}",
        .fn = cmd_log_tail,
    },
    {
        .method = "perf.snapshot",
        .summary = "immediate current-frame perf view from nt_metrics' last frame (frame_ms/gpu_ms null until valid)",
        .params_shape = "{}",
        .result_shape = "{fps:number,frame_ms:number|null,cpu_ms:number,gpu_ms:number|null,draw_calls:number,user_counters:object}",
        .fn = cmd_perf_snapshot,
    },
    {
        .method = "perf.stats",
        .summary = "windowed perf aggregates per channel (avg/median/p95/p99/p99_9) + fps-lows + over_budget_pct",
        .params_shape = "{channels?:[string], budget_ms?:number}",
        .result_shape = "{channels:object,user_channels:object,fps_low_1pct:number,fps_low_01pct:number,over_budget_pct:number,budget_ms:number}",
        .fn = cmd_perf_stats,
    },
    {
        .method = "perf.reset",
        .summary = "clear the metrics window (counts -> 0) without tearing down state",
        .params_shape = "{}",
        .result_shape = "{reset:bool}",
        .fn = cmd_perf_reset,
    },
    {
        .method = "entity.list",
        .summary = "live entities: core fields (id/index/generation/enabled) + each present component as a named group (empty {} when it has no describe); fully paginated with honest total; "
                   "component-set filter: has every `all` + at least one `any` + none of `none` (`component` is sugar for all:[x])",
        .params_shape = "{offset?:number, limit?:number, component?:string, all?:[string], any?:[string], none?:[string]}",
        .result_shape = "{total:number,entities:[{id,index,generation,enabled,<component>:{...}}]}",
        .fn = cmd_entity_list,
    },
    {
        .method = "resource.list",
        .summary = "open packs and closed ones still in use, and what each declared name shows: `current` and `pending` are the assets shown and assigned, null when there is none; "
                   "a handle without `current` is an object bound by the game; names paginated with total",
        .params_shape = "{offset?:number, limit?:number}",
        .result_shape = "{packs:[{id,path,state,closed,entry_count,resident_bytes}],total:number,names:[{resource:string,name?:string,type,state,handle,"
                        "current:{pack,entry:string,name?:string}|null,pending:{pack,entry:string,name?:string}|null}]}",
        .fn = cmd_resource_list,
    },
};

void nt_devapi_register_obs(void) { nt_devapi_register(k_obs_cmds, NT_COUNTOF(k_obs_cmds), NULL); }
