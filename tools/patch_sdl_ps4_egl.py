
#!/usr/bin/env python3
"""Use the PS4 Piglet module to resolve EGL functions in SDL-PS4."""

from pathlib import Path

path = Path("SDL-PS4/src/video/SDL_egl.c")
source = path.read_text()

include_anchor = '#include "SDL_loadso.h"\n'
include_line = '#include "ps4/SDL_ps4opengles.h"'

if include_line not in source:
    if include_anchor not in source:
        raise SystemExit("Could not find SDL_loadso.h include")
    source = source.replace(
        include_anchor,
        include_anchor
        + "\n#if defined(SDL_VIDEO_DRIVER_PS4)\n"
        + include_line
        + "\n#endif\n",
        1,
    )

old_macro = r'''#if defined(SDL_VIDEO_STATIC_ANGLE) || defined(SDL_VIDEO_DRIVER_VITA)
#define LOAD_FUNC(NAME) \
_this->egl_data->NAME = (void *)NAME;
#else
#define LOAD_FUNC(NAME) \
_this->egl_data->NAME = SDL_LoadFunction(_this->egl_data->dll_handle, #NAME); \
if (!_this->egl_data->NAME) \
{ \
    return SDL_SetError("Could not retrieve EGL function " #NAME); \
}
#endif'''

new_macro = r'''#if defined(SDL_VIDEO_DRIVER_PS4)
#define LOAD_FUNC(NAME) \
_this->egl_data->NAME = PS4_GLES_GetProcAddress(_this, #NAME); \
if (!_this->egl_data->NAME) \
{ \
    return SDL_SetError("PS4 Piglet does not export EGL function " #NAME); \
}
#elif defined(SDL_VIDEO_STATIC_ANGLE) || defined(SDL_VIDEO_DRIVER_VITA)
#define LOAD_FUNC(NAME) \
_this->egl_data->NAME = (void *)NAME;
#else
#define LOAD_FUNC(NAME) \
_this->egl_data->NAME = SDL_LoadFunction(_this->egl_data->dll_handle, #NAME); \
if (!_this->egl_data->NAME) \
{ \
    return SDL_SetError("Could not retrieve EGL function " #NAME); \
}
#endif'''

if old_macro in source:
    source = source.replace(old_macro, new_macro, 1)
elif new_macro not in source:
    raise SystemExit("Could not find SDL EGL LOAD_FUNC macro")

old_guard = (
    "#if !defined(SDL_VIDEO_STATIC_ANGLE) "
    "&& !defined(SDL_VIDEO_DRIVER_VITA)\n"
)
new_guard = (
    "#if !defined(SDL_VIDEO_STATIC_ANGLE) "
    "&& !defined(SDL_VIDEO_DRIVER_VITA) "
    "&& !defined(SDL_VIDEO_DRIVER_PS4)\n"
)

if old_guard in source:
    source = source.replace(old_guard, new_guard, 1)
elif new_guard not in source:
    raise SystemExit("Could not find SDL EGL library-loading guard")

path.write_text(source)

# Verify all required changes actually landed.
result = path.read_text()
for marker in (
    include_line,
    "PS4_GLES_GetProcAddress(_this, #NAME)",
    "&& !defined(SDL_VIDEO_DRIVER_PS4)",
):
    if marker not in result:
        raise SystemExit("Patch verification failed: " + marker)

print("PS4 EGL resolver patch applied and verified.")
