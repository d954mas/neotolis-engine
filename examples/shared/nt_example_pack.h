#ifndef NT_EXAMPLE_PACK_H
#define NT_EXAMPLE_PACK_H

/* Where an example takes its packs from: on native a file next to the program; on web a URL, next to the page or, with
 * NT_CDN_URL, on the CDN. */

#include "resource/nt_resource.h"

/* The path of a pack, from string literals; `file` may be a printf format. */
#ifdef NT_CDN_URL
#define NT_EXAMPLE_PACK(example, file) NT_CDN_URL "/" example "/" file
#else
#define NT_EXAMPLE_PACK(example, file) "assets/" file
#endif

static inline nt_pack_t nt_example_open_pack(const char *path) {
#ifdef NT_PLATFORM_WEB
    return nt_resource_open_url(path, &(nt_resource_url_options_t){.max_attempts = 0, .retry_delay_ms = 500, .max_retry_delay_ms = 8000, .idle_timeout_ms = 30000});
#else
    return nt_resource_open_file(path);
#endif
}

#endif /* NT_EXAMPLE_PACK_H */
