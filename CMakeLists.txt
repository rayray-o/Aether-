
cmake_minimum_required(VERSION 3.20)
project(Aether LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED OO_PS4_TOOLCHAIN OR OO_PS4_TOOLCHAIN STREQUAL "")
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN is required")
endif()

if(NOT DEFINED GOLDHEN_SDK_DIR OR GOLDHEN_SDK_DIR STREQUAL "")
    message(FATAL_ERROR "GOLDHEN_SDK_DIR is required")
endif()

set(OO "${OO_PS4_TOOLCHAIN}")
set(GH "${GOLDHEN_SDK_DIR}")

set(AETHER_PS4_ABI_INCLUDE
    "${CMAKE_SOURCE_DIR}/tools/ps4-abi/include"
)

set(AETHER_PS4_ABI_C_PROBE
    "${CMAKE_SOURCE_DIR}/tools/ps4-abi/pthread_abi_probe.c"
)

set(AETHER_PS4_ABI_CPP_PROBE
    "${CMAKE_SOURCE_DIR}/tools/ps4-abi/pthread_abi_probe.cpp"
)

find_program(LLD_EXECUTABLE NAMES ld.lld REQUIRED)
find_program(READELF_EXECUTABLE NAMES readelf REQUIRED)

set(CREATE_FSELF "${OO}/bin/linux/create-fself")

set(AETHER_APP_PAID "0x3800000000000035")
set(AETHER_APP_AUTHINFO
    "000000000000000000000000001C004000FF000000000080000000000000000000000000000000000000008000400040000000000000008000000000000000080040FFFF000000F000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
)

foreach(required
    "${OO}/link.x"
    "${OO}/lib/crt1.o"
    "${OO}/include/SDL2/SDL.h"
    "${OO}/lib/libSDL2.a"
    "${OO}/include/ft2build.h"
    "${OO}/lib/libSceFreeType.so"
    "${GH}/include/GoldHEN.h"
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
    "${GH}/crt/crtprx.c"
    "${CREATE_FSELF}"
    "${CMAKE_SOURCE_DIR}/app/freetype_compat.h"
    "${AETHER_PS4_ABI_INCLUDE}/bits/alltypes.h"
    "${AETHER_PS4_ABI_C_PROBE}"
    "${AETHER_PS4_ABI_CPP_PROBE}"
)
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "Required build file missing: ${required}")
    endif()
endforeach()

set(ORBIS_FLAGS
    --target=x86_64-pc-freebsd12-elf
    -fPIC
    -funwind-tables
    -O2
    -isysroot "${OO}"
)

# IMPORTANT:
# libc++ headers must come before the pthread ABI overlay.
# The overlay must come before the stock OpenOrbis system headers.
set(ORBIS_INCLUDE
    "${OO}/include/c++/v1"
    "${AETHER_PS4_ABI_INCLUDE}"
    "${OO}/include"
    "${OO}/include/SDL2"
    "${OO}/usr/include"
    "${GH}/include"
)

set(ORBIS_LIB_DIR "${OO}/lib")

add_library(aether_app_objects OBJECT
    app/main.cpp
    "${AETHER_PS4_ABI_C_PROBE}"
    "${AETHER_PS4_ABI_CPP_PROBE}"
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
)

target_include_directories(aether_app_objects PRIVATE
    ${ORBIS_INCLUDE}
)

target_compile_options(aether_app_objects PRIVATE
    ${ORBIS_FLAGS}
    -include "${CMAKE_SOURCE_DIR}/app/freetype_compat.h"
)

set(APP_RELATIVE_DIR "aether_app/x64/Debug")
set(APP_ELF "${CMAKE_BINARY_DIR}/${APP_RELATIVE_DIR}/AetherApp.elf")
set(APP_OELF "${CMAKE_BINARY_DIR}/AetherApp.oelf")
set(APP_EBOOT "${CMAKE_BINARY_DIR}/eboot.bin")

add_custom_command(
    OUTPUT "${APP_ELF}"

    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "${CMAKE_BINARY_DIR}/${APP_RELATIVE_DIR}"

    COMMAND "${LLD_EXECUTABLE}"
        -m elf_x86_64
        -pie
        --script "${OO}/link.x"
        --eh-frame-hdr
        -o "${APP_ELF}"
        "-L${ORBIS_LIB_DIR}"

        $<TARGET_OBJECTS:aether_app_objects>

        -lc
        -lkernel
        -lc++
        -lSceLibcInternal
        -lSceUserService
        -lSceVideoOut
        -lSceAudioOut
        -lScePad
        -lSceSysmodule
        -lSceFreeType
        -lSDL2
        -lSceSystemService
        -lSceSysUtil
        -lScePigletv2VSH

        "${OO}/lib/crt1.o"

    COMMAND bash -c
        "set -eu; '${READELF_EXECUTABLE}' -d '${APP_ELF}' > '${CMAKE_BINARY_DIR}/aether_dynamic.txt'; if grep -E 'NEEDED.*\\[/' '${CMAKE_BINARY_DIR}/aether_dynamic.txt'; then echo 'FATAL: absolute shared-library dependency found'; exit 1; fi; echo 'PASS: no absolute shared-library dependencies'"

    DEPENDS aether_app_objects

    COMMAND_EXPAND_LISTS
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    VERBATIM
)

add_custom_command(
    OUTPUT "${APP_EBOOT}" "${APP_OELF}"

    COMMAND "${CREATE_FSELF}"
        "-in=${APP_RELATIVE_DIR}/AetherApp.elf"
        "--out=${APP_OELF}"
        "--eboot=${APP_EBOOT}"
        --paid "${AETHER_APP_PAID}"
        --authinfo "${AETHER_APP_AUTHINFO}"

    DEPENDS "${APP_ELF}"

    COMMENT "Generating Aether application SELF with Piglet-compatible authorization"

    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    VERBATIM
)

add_custom_target(aether_app ALL
    DEPENDS "${APP_EBOOT}" "${APP_OELF}"
)

add_library(aether_plugin_objects OBJECT
    plugin/main.cpp
    "${GH}/crt/crtprx.c"
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
    "${GH}/source/Detour.c"
    "${GH}/source/HDE64.c"
    "${GH}/source/Patcher.c"
    "${GH}/source/Utilities.c"
)

set_source_files_properties(
    "${GH}/crt/crtprx.c"
    PROPERTIES COMPILE_OPTIONS
    "--target=x86_64-pc-linux-gnu;-fPIC;-fno-builtin;-nostdlib;-isysroot;${OO};-isystem;${OO}/include"
)

target_include_directories(aether_plugin_objects PRIVATE
    ${ORBIS_INCLUDE}
)

target_compile_definitions(aether_plugin_objects PRIVATE
    DEBUG=0
    __USE_KLOG__
)

target_compile_options(aether_plugin_objects PRIVATE
    ${ORBIS_FLAGS}
)

set(PLUGIN_RELATIVE_DIR "aether_plugin/x64/Debug")
set(PLUGIN_ELF "${CMAKE_BINARY_DIR}/${PLUGIN_RELATIVE_DIR}/AetherPlugin.elf")
set(PLUGIN_OELF "${CMAKE_BINARY_DIR}/AetherPlugin.oelf")
set(PLUGIN_PRX "${CMAKE_BINARY_DIR}/Aether.prx")

add_custom_command(
    OUTPUT "${PLUGIN_ELF}"

    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "${CMAKE_BINARY_DIR}/${PLUGIN_RELATIVE_DIR}"

    COMMAND "${LLD_EXECUTABLE}"
        -m elf_x86_64
        --script "${OO}/link.x"
        -e _init
        --eh-frame-hdr
        -o "${PLUGIN_ELF}"
        "-L${ORBIS_LIB_DIR}"

        $<TARGET_OBJECTS:aether_plugin_objects>

        -lSceLibcInternal
        -lkernel
        -lSceSysmodule

    DEPENDS aether_plugin_objects

    COMMAND_EXPAND_LISTS
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    VERBATIM
)

add_custom_command(
    OUTPUT "${PLUGIN_PRX}" "${PLUGIN_OELF}"

    COMMAND "${CREATE_FSELF}"
        "-in=${PLUGIN_RELATIVE_DIR}/AetherPlugin.elf"
        "--out=${PLUGIN_OELF}"
        "--lib=${PLUGIN_PRX}"
        --paid 0x3800000000000011

    DEPENDS "${PLUGIN_ELF}"

    COMMENT "Generating Aether GoldHEN PRX"

    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    VERBATIM
)

add_custom_target(aether_plugin ALL
    DEPENDS "${PLUGIN_PRX}" "${PLUGIN_OELF}"
)

add_custom_target(aether_validate ALL
    COMMAND bash -c
        "set -eu; for f in '${APP_ELF}' '${APP_OELF}' '${APP_EBOOT}' '${PLUGIN_ELF}' '${PLUGIN_OELF}' '${PLUGIN_PRX}'; do if [ ! -s \"$f\" ]; then echo \"MISSING OR EMPTY: $f\"; exit 1; fi; echo \"OK: $f ($(stat -c%s \"$f\") bytes)\"; done"

    DEPENDS aether_app aether_plugin
    VERBATIM
)
