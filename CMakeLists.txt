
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

foreach(required
    "${OO}/link.x"
    "${OO}/lib/crt1.o"
    "${OO}/include"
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
    "${OO}/include/c++/v1"
    "${GH}/include"
)

set(ORBIS_LINK
    -fuse-ld=lld
    "-L${OO}/lib"
    "-Wl,-m,elf_x86_64"
    "-Wl,--script=${OO}/link.x"
    "-Wl,--eh-frame-hdr"
)

# ------------------------------------------------------------
# AETHER APPLICATION
# ------------------------------------------------------------

add_executable(aether_app
    app/main.cpp
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
)

target_include_directories(aether_app PRIVATE
    ${ORBIS_INCLUDE}
)

target_compile_options(aether_app PRIVATE
    ${ORBIS_FLAGS}
)

target_link_options(aether_app PRIVATE
    ${ORBIS_LINK}
    -Wl,-e,_start
    "${OO}/lib/crt1.o"
)

target_link_libraries(aether_app PRIVATE
    c
    kernel
    c++
    SceUserService
    SceVideoOut
    SceAudioOut
    ScePad
    SceSysmodule
    SceFreeType
    SDL2
    SDL2_image
)

# IMPORTANT: unique ELF name prevents Ninja duplicate outputs.
set_target_properties(aether_app PROPERTIES
    OUTPUT_NAME AetherApp
    SUFFIX ".elf"
)

add_custom_command(TARGET aether_app POST_BUILD
    COMMAND "${OO}/bin/linux/create-fself"
        "-in=$<TARGET_FILE:aether_app>"
        "-out=${CMAKE_BINARY_DIR}/eboot.bin"
        --eboot eboot.bin
        --paid 0x3800000000000011
    COMMENT "Creating Aether eboot.bin"
    VERBATIM
)

# ------------------------------------------------------------
# AETHER GOL​​DHEN PLUGIN
# ------------------------------------------------------------

add_executable(aether_plugin
    plugin/main.cpp
    "${GH}/crt/crtprx.c"
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
    "${GH}/source/Detour.c"
    "${GH}/source/HDE64.c"
    "${GH}/source/Patcher.c"
    "${GH}/source/Utilities.c"
)

target_include_directories(aether_plugin PRIVATE
    ${ORBIS_INCLUDE}
)

target_compile_definitions(aether_plugin PRIVATE
    DEBUG=0
    __USE_KLOG__
)

target_compile_options(aether_plugin PRIVATE
    ${ORBIS_FLAGS}
)

target_link_options(aether_plugin PRIVATE
    ${ORBIS_LINK}
    -Wl,-e,_init
)

target_link_libraries(aether_plugin PRIVATE
    SceLibcInternal
    kernel
    SceSysmodule
)

# IMPORTANT: separate name from the app ELF.
set_target_properties(aether_plugin PROPERTIES
    OUTPUT_NAME AetherPlugin
    SUFFIX ".elf"
)

add_custom_command(TARGET aether_plugin POST_BUILD
    COMMAND "${OO}/bin/linux/create-fself"
        "-in=$<TARGET_FILE:aether_plugin>"
        "-out=${CMAKE_BINARY_DIR}/Aether.prx"
        --lib=Aether.prx
        --paid 0x3800000000000011
    COMMENT "Creating Aether.prx"
    VERBATIM
)

# ------------------------------------------------------------
# BUILD VALIDATION
# ------------------------------------------------------------

add_custom_target(aether_validate ALL
    COMMAND "${CMAKE_COMMAND}" -E echo "Checking Aether outputs..."
    COMMAND "${CMAKE_COMMAND}" -E env bash -c
        "test -s '${CMAKE_BINARY_DIR}/eboot.bin' && test -s '${CMAKE_BINARY_DIR}/Aether.prx'"
    DEPENDS aether_app aether_plugin
    VERBATIM
)
