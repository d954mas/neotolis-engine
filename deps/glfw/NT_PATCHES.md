# Local GLFW patches

The vendored GLFW 3.4 carries these changes. Reapply them on every GLFW update unless upstream
already fixes the behavior. Search the sources for "NT patch N".

1. **Win32 absolute raw motion** (`src/win32_window.c`, `src/win32_platform.h`). With raw motion
   and a disabled cursor, an absolute device (RDP, virtual machines, tablets) measured its motion
   from the recentered cursor, so the camera spun every frame. Each absolute report now measures
   from the same device's previous report; relative reports from another mouse in between keep it.
2. **Wayland pointer lock without constraints** (`src/wl_window.c`). A compositor with
   `relative_pointer_manager` but no `pointer_constraints` crashed on a NULL proxy when the cursor
   was disabled. GLFW now reports `GLFW_FEATURE_UNAVAILABLE` instead.
3. **Win32 raw input without allocation** (`src/win32_window.c`). Upstream grew a heap buffer on the
   first `WM_INPUT`, inside the engine's event pump. A mouse packet fits a `RAWINPUT` on the stack;
   anything else is rejected.
