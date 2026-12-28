nt_add_module(nt_resource LOG_DOMAIN "resource"
    nt_resource.c
    nt_resource.h
)
# Packs come over nt_http on web and from nt_fs on native.
target_link_libraries(nt_resource PUBLIC nt_core nt_shared nt_log_interface nt_time nt_hash
    $<IF:$<BOOL:${EMSCRIPTEN}>,nt_http_interface,nt_fs_interface>)
target_compile_definitions(nt_resource PUBLIC NT_RESOURCE_TIMING_ENABLED=$<BOOL:${NT_RESOURCE_TIMING_ENABLED}>)
target_compile_definitions(nt_resource PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
