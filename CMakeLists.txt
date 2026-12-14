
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

find_program(LLD_EXECUTABLE NAMES ld.lld REQUIRED)

foreach(required
    "${OO}/link.x"
    "${OO}/lib/crt1.o"
    "${OO}/include/SDL2/SDL.h"
    "${OO}/lib/libSDL2.a"
    "${GH}/include/GoldHEN.h"
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
    "${GH}/crt/crtprx.c"
)
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "Required build file missing: ${required}")
    endif()
endforeach()

set(ORBIS_FLAGS
    --target=x86_64-pc-freebsd12-elf
    -fPIC
    -funwind-tables
    -isysroot "${OO}"
)

set(ORBIS_INCLUDE
    "${OO}/include"
    "${OO}/include/SDL2"
    "${OO}/include/c++/v1"
    "${GH}/include"
)

set(ORBIS_LIB_DIR "${OO}/lib")

# ------------------------------------------------------------
# AETHER APPLICATION OBJECTS
# ------------------------------------------------------------

add_library(aether_app_objects OBJECT
    app/main.cpp
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
)

target_include_directories(aether_app_objects PRIVATE
    ${ORBIS_INCLUDE}
)

target_compile_options(aether_app_objects PRIVATE
    ${ORBIS_FLAGS}
)

set(APP_ELF "${CMAKE_BINARY_DIR}/AetherApp.elf")
set(APP_EBOOT "${CMAKE_BINARY_DIR}/eboot.bin")

add_custom_command(
    OUTPUT "${APP_ELF}"
    COMMAND "${LLD_EXECUTABLE}"
        -m elf_x86_64
        -pie
        --script "${OO}/link.x"
        --eh-frame-hdr
        -o "${APP_ELF}"
        "-L${ORBIS_LIB_DIR}"
        "${OO}/lib/crt1.o"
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
        -lSDL2_image
    DEPENDS aether_app_objects
    COMMENT "Linking Aether PS4 application with OpenOrbis ld.lld"
    COMMAND_EXPAND_LISTS
    VERBATIM
)

add_custom_command(
    OUTPUT "${APP_EBOOT}"
    COMMAND "${OO}/bin/linux/create-fself"
        "-in=${APP_ELF}"
        "-out=${APP_EBOOT}"
        --eboot eboot.bin
        --paid 0x3800000000000011
    DEPENDS "${APP_ELF}"
    COMMENT "Creating Aether eboot.bin"
    VERBATIM
)

add_custom_target(aether_app ALL
    DEPENDS "${APP_EBOOT}"
)

# ------------------------------------------------------------
# AETHER GOLDHEN PRX OBJECTS
# ------------------------------------------------------------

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

set(PLUGIN_ELF "${CMAKE_BINARY_DIR}/AetherPlugin.elf")
set(PLUGIN_PRX "${CMAKE_BINARY_DIR}/Aether.prx")

add_custom_command(
    OUTPUT "${PLUGIN_ELF}"
    COMMAND "${LLD_EXECUTABLE}"
        -m elf_x86_64
        -pie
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
    COMMENT "Linking Aether GoldHEN PRX with the official SDK linker convention"
    COMMAND_EXPAND_LISTS
    VERBATIM
)

add_custom_command(
    OUTPUT "${PLUGIN_PRX}"
    COMMAND "${OO}/bin/linux/create-fself"
        "-in=${PLUGIN_ELF}"
        "-out=${PLUGIN_PRX}"
        --lib=Aether.prx
        --paid 0x3800000000000011
    DEPENDS "${PLUGIN_ELF}"
    COMMENT "Creating Aether.prx"
    VERBATIM
)

add_custom_target(aether_plugin ALL
    DEPENDS "${PLUGIN_PRX}"
)

# ------------------------------------------------------------
# VALIDATION
# ------------------------------------------------------------

add_custom_target(aether_validate ALL
    COMMAND "${CMAKE_COMMAND}" -E echo "Validating Aether outputs..."
    COMMAND "${CMAKE_COMMAND}" -E env bash -c
        "test -s '${APP_EBOOT}' && test -s '${PLUGIN_PRX}'"
    DEPENDS aether_app aether_plugin
    VERBATIM
)
