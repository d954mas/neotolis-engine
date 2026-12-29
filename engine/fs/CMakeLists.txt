# nt_fs -- reads files; native only, the browser has no filesystem. A wasm link naming nt_fs fails with "unable to
# find library -lnt_fs"; including nt_fs.h there is a #error.
if(NOT EMSCRIPTEN)
    nt_add_module(nt_fs LOG_DOMAIN "fs" nt_fs.c nt_fs.h)
    target_link_libraries(nt_fs PUBLIC nt_core)
    target_compile_definitions(nt_fs PRIVATE _CRT_SECURE_NO_WARNINGS)
    nt_set_static_crt(nt_fs)
endif()
