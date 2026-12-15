# nt_input -- input state: platform events apply to the next frame, nt_input_poll publishes it. One
# platform-free implementation: the window module's platform pump and the devapi input group feed it.

nt_add_module(nt_input LOG_DOMAIN "input"
    nt_input.c
    nt_input.h
    nt_input_feed.h
)

target_link_libraries(nt_input PUBLIC nt_core)
if(NT_INPUT_MAX_GAMEPADS AND NT_DEVAPI_ENABLED AND NT_DEVAPI_GROUP_INPUT)
    target_compile_definitions(nt_input PUBLIC NT_INPUT_BOT_GAMEPADS=1)
else()
    target_compile_definitions(nt_input PUBLIC NT_INPUT_BOT_GAMEPADS=0)
endif()
