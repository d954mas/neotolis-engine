nt_add_module(nt_hash LOG_DOMAIN "hash"
    nt_hash.c
    nt_hash.h
)

target_link_libraries(nt_hash PUBLIC nt_core)
target_include_directories(nt_hash SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../deps/xxhash)
