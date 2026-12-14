
cmake_minimum_required(VERSION 3.20)

project(Aether LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED OO_PS4_TOOLCHAIN)
    message(FATAL_ERROR "OO_PS4_TOOLCHAIN is required")
endif()

if(NOT DEFINED GOLDHEN_SDK_DIR)
    message(FATAL_ERROR "GOLDHEN_SDK_DIR is required")
endif()

set(OO "${OO_PS4_TOOLCHAIN}")
set(GH "${GOLDHEN_SDK_DIR}")

if(NOT EXISTS "${OO}/link.x")
    message(FATAL_ERROR "Invalid OpenOrbis toolchain")
endif()

if(NOT EXISTS "${GH}/include/GoldHEN.h")
    message(FATAL_ERROR "Invalid GoldHEN SDK")
endif()

set(ORBIS_FLAGS
    --target=x86_64-pc-freebsd12-elf
    -fPIC
    -funwind-tables
    -fno-exceptions
    -fno-rtti
    -isysroot "${OO}"
)

set(ORBIS_INCLUDE
    "${OO}/include"
    "${OO}/include/c++/v1"
)

set(ORBIS_LINK
    -fuse-ld=lld
    "-L${OO}/lib"
    "-Wl,-m,elf_x86_64"
    "-Wl,--script=${OO}/link.x"
    "-Wl,--eh-frame-hdr"
)

set(APP_LIBS
    c
    kernel
    c++
    SceUserService
    SceVideoOut
    ScePad
    SceSysmodule
    SDL2
    SDL2_image
)

set(GH_SOURCES
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
    "${GH}/source/Detour.c"
    "${GH}/source/HDE64.c"
    "${GH}/source/Patcher.c"
    "${GH}/source/Utilities.c"
)

foreach(source IN LISTS GH_SOURCES)
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "Missing GoldHEN SDK source: ${source}")
    endif()
endforeach()

add_executable(aether_app
    app/main.cpp
    "${GH}/source/GoldHEN.c"
    "${GH}/source/Syscall.c"
)

target_include_directories(aether_app PRIVATE
    ${ORBIS_INCLUDE}
    "${GH}/include"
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
    ${APP_LIBS}
)

set_target_properties(aether_app PROPERTIES
    OUTPUT_NAME Aether
    SUFFIX ".elf"
)

add_custom_command(TARGET aether_app POST_BUILD
    COMMAND "${OO}/bin/linux/create-fself"
        -in="$<TARGET_FILE:aether_app>"
        -out="${CMAKE_BINARY_DIR}/eboot.bin"
        --eboot "eboot.bin"
        --paid 0x3800000000000011
    COMMENT "Creating Aether eboot.bin"
    VERBATIM
)

add_executable(aether_plugin
    plugin/main.cpp
    "${GH}/crt/crtprx.c"
    ${GH_SOURCES}
)

target_include_directories(aether_plugin PRIVATE
    ${ORBIS_INCLUDE}
    "${GH}/include"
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

set_target_properties(aether_plugin PROPERTIES
    OUTPUT_NAME Aether
    SUFFIX ".elf"
)

add_custom_command(TARGET aether_plugin POST_BUILD
    COMMAND "${OO}/bin/linux/create-fself"
        -in="$<TARGET_FILE:aether_plugin>"
        -out="${CMAKE_BINARY_DIR}/Aether.prx"
        --lib=Aether.prx
        --paid 0x3800000000000011
    COMMENT "Creating Aether PRX"
    VERBATIM
)
