# nt_gfx -- graphics rendering
#
# GL backend: WebGL 2 via Emscripten (GLES 3.0) or OpenGL 3.3 Core via glad (desktop).
# Basis Universal transcoder is swappable: nt_gfx links only its interface,
# the exe picks nt_basisu_transcoder or nt_basisu_transcoder_stub.

# Header-only interface carries nt_gfx.h's include root; the exe selects the impl.
nt_declare_interface(nt_gfx)
target_link_libraries(nt_gfx_interface INTERFACE nt_core)
target_compile_definitions(nt_gfx_interface INTERFACE NT_GFX_GPU_TIMING_ENABLED=$<BOOL:${NT_GFX_GPU_TIMING_ENABLED}>)
target_compile_definitions(nt_gfx_interface INTERFACE NT_GFX_CAPTURE_ENABLED=$<BOOL:${NT_GFX_CAPTURE_ENABLED}>)
# Sizes public enums and structs: every gfx composition (real, stub, test fake) reads it here.
target_compile_definitions(nt_gfx_interface INTERFACE NT_GFX_MAX_VERTEX_STREAMS=${NT_GFX_MAX_VERTEX_STREAMS})

if(EMSCRIPTEN)
    nt_add_module(nt_gfx LOG_DOMAIN "gfx"
        nt_gfx.c
        nt_gfx_frame.c
        gl/nt_gfx_gl.c
        gl/nt_gfx_gl_ctx_web.c
        nt_gfx.h
        nt_gfx_internal.h
        nt_gfx_frame.h
        gl/nt_gfx_gl_ctx.h
    )
    target_link_libraries(nt_gfx PUBLIC nt_core nt_pool nt_log_interface nt_hash nt_gfx_interface nt_basisu_transcoder_interface nt_meshwire_interface)
    if(NT_GFX_CAPTURE_ENABLED)
        target_link_libraries(nt_gfx PRIVATE nt_half) # replay reads narrow RGBA16F floats to halves
    endif()
    # The GL backend creates a WebGL2 context and nothing falls back to WebGL1.
    target_link_options(nt_gfx INTERFACE -sUSE_WEBGL2=1 -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2)
    # Opt-in web GL debug (NT_GFX_WEB_GL_DEBUG): link-time GL glue validation + per-call logging.
    if(NT_GFX_WEB_GL_DEBUG)
        target_link_options(nt_gfx INTERFACE -sGL_ASSERTIONS=1 -sGL_DEBUG=1)
    endif()
else()
    nt_add_module(nt_gfx LOG_DOMAIN "gfx"
        nt_gfx.c
        nt_gfx_frame.c
        gl/nt_gfx_gl.c
        gl/nt_gfx_gl_ctx_native.c
        nt_gfx.h
        nt_gfx_internal.h
        nt_gfx_frame.h
        gl/nt_gfx_gl_ctx.h
    )
    target_link_libraries(nt_gfx PUBLIC nt_core nt_pool nt_log_interface nt_hash nt_gfx_interface nt_basisu_transcoder_interface nt_meshwire_interface)
    target_link_libraries(nt_gfx PRIVATE glad)
    # The native context loads GL through GLFW; the library resolves at exe link via nt_window.
    target_include_directories(nt_gfx PRIVATE $<TARGET_PROPERTY:glfw,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(nt_gfx PRIVATE NT_GFX_NATIVE_GL_DEBUG=$<BOOL:${NT_GFX_NATIVE_GL_DEBUG}>)
    find_package(OpenGL REQUIRED)
    target_link_libraries(nt_gfx PRIVATE OpenGL::GL)
endif()

# Null graphics implementation for executables that do not render.
nt_add_module(nt_gfx_stub LOG_DOMAIN "gfx_stub"
    stub/nt_gfx_stub.c
    nt_gfx.h
)
target_link_libraries(nt_gfx_stub PUBLIC nt_core nt_gfx_interface)

# Capture text: linked by the devapi gfx group, tools/frame_inspector and tests; it owns the GL call names, so reading needs no gfx backend.
if(NT_GFX_CAPTURE_ENABLED)
    nt_add_module(nt_gfx_capture_text LOG_DOMAIN "gfx"
        nt_gfx_capture_text.c
        nt_gfx_capture_text.h
    )
    target_link_libraries(nt_gfx_capture_text PUBLIC nt_core nt_gfx_interface nt_log_interface PRIVATE nt_hash)
endif()
