nt_add_module(nt_resource LOG_DOMAIN "resource"
   nt_resource.c
   nt_resource.h
)
target_link_libraries(nt_resource PUBLIC nt_core nt_shared nt_log_interface nt_time nt_hash nt_http_interface)
if(NOT EMSCRIPTEN)
    target_link_libraries(nt_resource PRIVATE nt_fs)
endif()
