#include "expected.h"

#if defined(NT426_CHECK_LOG)
#include "log/nt_log.h"
_Static_assert(NT_LOG_MIN_LEVEL == NT426_EXPECT_LOG, "log interface floor");
#elif defined(NT426_CHECK_CORE) || defined(NT426_CHECK_COMPONENT)
#include "core/nt_assert.h"
#include "introspect/nt_introspect.h"
#if defined(NT426_CHECK_COMPONENT)
#include "transform_comp/nt_transform_comp.h"
#endif
_Static_assert(NT_INTROSPECT_ENABLED == NT426_EXPECT_INTROSPECT, "core introspection configuration");
_Static_assert(NT_INTROSPECT_WRITE_ENABLED == NT426_EXPECT_INTROSPECT_WRITE, "core introspection write configuration");
_Static_assert(NT_LOG_MIN_LEVEL == NT426_EXPECT_LOG, "core log floor");
_Static_assert(NT_ASSERT_MODE == NT426_EXPECT_ASSERT_MODE, "core assert configuration");
_Static_assert(NT_HASH_LABELS == NT426_EXPECT_HASH_LABELS, "core hash labels configuration");
#elif defined(NT426_CHECK_SKELETAL)
#include "skeletal/nt_skeletal.h"
_Static_assert(NT_ASSERT_MODE == NT426_EXPECT_ASSERT_MODE, "skeletal assert configuration");
_Static_assert(NT_SKELETAL_CHECKS == NT426_EXPECT_SKELETAL_CHECKS, "skeletal check configuration");
#elif defined(NT426_CHECK_UI) || defined(NT426_CHECK_UI_STUB)
#include "ui/nt_ui.h"
_Static_assert(NT_UI_CHECKS == NT426_EXPECT_UI_CHECKS, "UI check configuration");
_Static_assert(NT_UI_TIMING_ENABLED == NT426_EXPECT_UI_TIMING, "UI timing configuration");
#if defined(NT426_CHECK_UI_STUB)
_Static_assert(NT_UI_DEBUG_TOOLS == 1, "UI stub keeps its existing probe contract");
#endif
#elif defined(NT426_CHECK_INPUT)
#include "input/nt_input.h"
#elif defined(NT426_CHECK_UI_RICH)
#include "ui/nt_ui.h"
#include "ui/nt_ui_rich_text.h"
#elif defined(NT426_CHECK_RESOURCE)
#include "resource/nt_resource.h"
_Static_assert(NT_RESOURCE_TIMING_ENABLED == NT426_EXPECT_RESOURCE_TIMING, "resource timing configuration");
#elif defined(NT426_CHECK_GFX)
#include "graphics/nt_gfx.h"
_Static_assert(NT_GFX_GPU_TIMING_ENABLED == NT426_EXPECT_GFX_GPU_TIMING, "GPU timing interface configuration");
_Static_assert(NT_GFX_CAPTURE_ENABLED == NT426_EXPECT_GFX_CAPTURE, "gfx capture interface configuration");
#elif defined(NT426_CHECK_METRICS)
#include "metrics/nt_metrics.h"
_Static_assert(NT_METRICS_ENABLED == NT426_EXPECT_METRICS, "metrics target configuration");
#elif defined(NT426_CHECK_RING)
#include "log/nt_log_ring.h"
_Static_assert(NT_LOG_RING_ENABLED == NT426_EXPECT_LOG_RING, "ring target configuration");
#else
#error "Select a diagnostics consumer"
#endif

#if defined(NT426_CHECK_INPUT) || defined(NT426_CHECK_UI) || defined(NT426_CHECK_UI_STUB) || defined(NT426_CHECK_UI_RICH)
_Static_assert(NT_INPUT_GAMEPAD_ENABLED == NT426_EXPECT_INPUT_GAMEPAD, "public input layout configuration");
_Static_assert(sizeof(nt_input_t) == 820 + (NT426_EXPECT_INPUT_GAMEPAD ? 36 * NT426_EXPECT_MAX_GAMEPADS : 0), "consumer input frame size");
#endif
