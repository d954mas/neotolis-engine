#ifndef NT_TEST_HELPER_UI_FX_DESC_H
#define NT_TEST_HELPER_UI_FX_DESC_H

#include <stdint.h>

#include "ui/nt_ui.h"

/* A frame desc whose layout w x h covers a w x h device rect at 1 px per dp; the rest by designator. */
#define UI_FX_DESC(w, h, ...) (&(nt_ui_frame_desc_t){.mapping = {(w), (h), {0, 0, (int32_t)(w), (int32_t)(h)}}, .px_per_dp = 1.0F, __VA_ARGS__})

#endif /* NT_TEST_HELPER_UI_FX_DESC_H */
