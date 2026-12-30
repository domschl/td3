cmake_minimum_required(VERSION 3.24)
project(td3 VERSION 0.3.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(VULKAN REQUIRED IMPORTED_TARGET vulkan)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
pkg_check_modules(PNG REQUIRED IMPORTED_TARGET libpng)
pkg_check_modules(JPEG REQUIRED IMPORTED_TARGET libjpeg)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
find_program(GLSLC glslc REQUIRED)

pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
set(WL_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${WL_GEN_DIR}")

function(td3_add_wayland_protocol out_sources xml_rel prefix)
    set(xml_path "${WAYLAND_PROTOCOLS_DIR}/${xml_rel}")
    set(hdr_path "${WL_GEN_DIR}/${prefix}-client-protocol.h")
    set(src_path "${WL_GEN_DIR}/${prefix}-protocol.c")
    add_custom_command(
        OUTPUT "${hdr_path}"
        COMMAND "${WAYLAND_SCANNER}" client-header "${xml_path}" "${hdr_path}"
        DEPENDS "${xml_path}"
        COMMENT "wayland-scanner client-header ${prefix}"
    )
    add_custom_command(
        OUTPUT "${src_path}"
        COMMAND "${WAYLAND_SCANNER}" private-code "${xml_path}" "${src_path}"
        DEPENDS "${xml_path}"
        COMMENT "wayland-scanner private-code ${prefix}"
    )
    list(APPEND ${out_sources} "${hdr_path}" "${src_path}")
    set(${out_sources} "${${out_sources}}" PARENT_SCOPE)
endfunction()

set(WL_PROTOCOL_FILES "")
td3_add_wayland_protocol(WL_PROTOCOL_FILES "stable/xdg-shell/xdg-shell.xml" "xdg-shell")
td3_add_wayland_protocol(WL_PROTOCOL_FILES "unstable/xdg-decoration/xdg-decoration-unstable-v1.xml" "xdg-decoration-unstable-v1")
td3_add_wayland_protocol(WL_PROTOCOL_FILES "staging/fractional-scale/fractional-scale-v1.xml" "fractional-scale-v1")
td3_add_wayland_protocol(WL_PROTOCOL_FILES "stable/viewporter/viewporter.xml" "viewporter")
td3_add_wayland_protocol(WL_PROTOCOL_FILES "unstable/text-input/text-input-unstable-v3.xml" "text-input-unstable-v3")

add_library(td3_wl_protocols STATIC ${WL_PROTOCOL_FILES})
target_include_directories(td3_wl_protocols PUBLIC "${WL_GEN_DIR}")
target_link_libraries(td3_wl_protocols PUBLIC PkgConfig::WAYLAND_CLIENT)
target_compile_options(td3_wl_protocols PRIVATE -w)

# Common strict warnings for td3 code
set(TD3_WARNINGS
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wstrict-prototypes
    -Werror=return-type
    -Wno-unused-parameter
    $<$<CONFIG:Release>:-D_FORTIFY_SOURCE=2;-fstack-protector-strong>
)

# Auto-incremented build version header (generated in build dir)
set(TD3_VER_HDR "${WL_GEN_DIR}/td3_version_gen.h")
set(TD3_BUILD_COUNT_FILE "${CMAKE_BINARY_DIR}/.td3_build_number")
set(TD3_VER_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
if(TD3_VER_BUILD_TYPE STREQUAL "")
    set(TD3_VER_BUILD_TYPE "Release")
endif()
if(NOT EXISTS "${TD3_VER_HDR}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -DVER_STR=${PROJECT_VERSION}
            -DBUILD_TYPE=${TD3_VER_BUILD_TYPE}
            -DOUT_HEADER=${TD3_VER_HDR}
            -DCOUNT_FILE=${TD3_BUILD_COUNT_FILE}
            -DSRC_DIR=${CMAKE_SOURCE_DIR}
            -P "${CMAKE_SOURCE_DIR}/cmake/gen_version.cmake"
    )
endif()
add_custom_target(td3_gen_version ALL
    COMMAND "${CMAKE_COMMAND}"
        -DVER_STR=${PROJECT_VERSION}
        -DBUILD_TYPE=${TD3_VER_BUILD_TYPE}
        -DOUT_HEADER=${TD3_VER_HDR}
        -DCOUNT_FILE=${TD3_BUILD_COUNT_FILE}
        -DSRC_DIR=${CMAKE_SOURCE_DIR}
        -P "${CMAKE_SOURCE_DIR}/cmake/gen_version.cmake"
    BYPRODUCTS "${TD3_VER_HDR}"
    COMMENT "Updating td3 build number"
)

# Headless core library (zero GUI/Vulkan dependencies)
add_library(td3_core STATIC
    src/core/td3_log.c
    src/core/td3_mem.c
    src/core/td3_math.c
    src/core/td3_config.c
    src/core/td3_cmd.c
    src/core/td3_history.c
    src/core/td3_version.c
)
add_dependencies(td3_core td3_gen_version)
target_include_directories(td3_core
    PUBLIC "${CMAKE_SOURCE_DIR}/src"
    PRIVATE "${WL_GEN_DIR}"
)
target_compile_definitions(td3_core PUBLIC _POSIX_C_SOURCE=200809L)
target_compile_options(td3_core PRIVATE ${TD3_WARNINGS})
target_link_libraries(td3_core PUBLIC m)

# Headless text & font atlas library (zero GUI/Vulkan dependencies)
add_library(td3_text STATIC
    src/text/td3_font.c
)
target_include_directories(td3_text PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_compile_options(td3_text PRIVATE ${TD3_WARNINGS})
target_link_libraries(td3_text PUBLIC
    td3_core
    PkgConfig::FREETYPE
    PkgConfig::HARFBUZZ
    PkgConfig::FONTCONFIG
)

# Headless document parser & unified VBOX/HBOX/GRID layout library
add_library(td3_doc STATIC
    src/doc/td3_math_parse.c
    src/doc/td3_parse.c
    src/doc/td3_image.c
    src/doc/td3_highlight.c
    src/doc/td3_exec.c
    src/doc/td3_layout.c
    src/doc/td3_editor.c
)
target_include_directories(td3_doc PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_compile_options(td3_doc PRIVATE ${TD3_WARNINGS})
target_link_libraries(td3_doc PUBLIC td3_core td3_text PkgConfig::PNG PkgConfig::JPEG)

# Headless semantic engine library (corpus, llama-server client, cache, UMAP)
find_package(Threads REQUIRED)
add_library(td3_sem STATIC
    src/sem/td3_corpus.c
    src/sem/td3_embed.c
    src/sem/td3_cache.c
    src/sem/td3_umap.c
    src/sem/td3_fileops.c
)
target_include_directories(td3_sem PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_compile_options(td3_sem PRIVATE ${TD3_WARNINGS})
target_link_libraries(td3_sem PUBLIC td3_core td3_doc Threads::Threads m)

# GLSL -> SPIR-V shader compilation
set(SHADER_OUT_DIR "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SHADER_OUT_DIR}")

set(SHADER_SOURCES
    grid.vert
    grid.frag
    text.vert
    text.frag
    image.frag
)
set(SHADER_SPV_OUTPUTS "")
foreach(sh ${SHADER_SOURCES})
    set(src "${CMAKE_SOURCE_DIR}/shaders/${sh}")
    set(dst "${SHADER_OUT_DIR}/${sh}.spv")
    add_custom_command(
        OUTPUT "${dst}"
        COMMAND "${GLSLC}" "${src}" -o "${dst}"
        DEPENDS "${src}"
        COMMENT "glslc ${sh}"
    )
    list(APPEND SHADER_SPV_OUTPUTS "${dst}")
endforeach()
add_custom_target(td3_shaders ALL DEPENDS ${SHADER_SPV_OUTPUTS})

# Main application executable (Wayland + Vulkan shell)
add_executable(td3
    src/main.c
    src/platform/td3_wayland.c
    src/gfx/td3_vulkan.c
)
add_dependencies(td3 td3_shaders)
target_include_directories(td3 PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(td3 PRIVATE
    _POSIX_C_SOURCE=200809L
    TD3_SHADER_DIR="${SHADER_OUT_DIR}"
)
target_compile_options(td3 PRIVATE ${TD3_WARNINGS})
target_link_libraries(td3 PRIVATE
    td3_core
    td3_text
    td3_doc
    td3_sem
    td3_wl_protocols
    PkgConfig::WAYLAND_CLIENT
    PkgConfig::XKBCOMMON
    PkgConfig::VULKAN
    m
)

# Headless CTest suite (no Wayland/Vulkan dependencies)
enable_testing()

add_executable(test_mem tests/test_mem.c)
target_include_directories(test_mem PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_mem PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_mem PRIVATE td3_core)
add_test(NAME test_mem COMMAND test_mem)

add_executable(test_math tests/test_math.c)
target_include_directories(test_math PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_math PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_math PRIVATE td3_core)
add_test(NAME test_math COMMAND test_math)

add_executable(test_config tests/test_config.c)
target_include_directories(test_config PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_config PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_config PRIVATE td3_core)
add_test(NAME test_config COMMAND test_config)

add_executable(test_cmd tests/test_cmd.c)
target_include_directories(test_cmd PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_cmd PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_cmd PRIVATE td3_core)
add_test(NAME test_cmd COMMAND test_cmd)

add_executable(test_text tests/test_text.c)
target_include_directories(test_text PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_text PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_text PRIVATE td3_text)
add_test(NAME test_text COMMAND test_text)

add_executable(test_parse tests/test_parse.c)
target_include_directories(test_parse PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_parse PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_parse PRIVATE td3_doc)
add_test(NAME test_parse COMMAND test_parse)

add_executable(test_highlight tests/test_highlight.c)
target_include_directories(test_highlight PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_highlight PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_highlight PRIVATE td3_doc)
add_test(NAME test_highlight COMMAND test_highlight)

add_executable(test_exec tests/test_exec.c)
target_include_directories(test_exec PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_exec PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_exec PRIVATE td3_doc)
add_test(NAME test_exec COMMAND test_exec)

add_executable(test_layout tests/test_layout.c)
target_include_directories(test_layout PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_layout PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_layout PRIVATE td3_doc)
add_test(NAME test_layout COMMAND test_layout)

add_executable(test_editor tests/test_editor.c)
target_include_directories(test_editor PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_editor PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_editor PRIVATE td3_doc)
add_test(NAME test_editor COMMAND test_editor)

add_executable(test_sem tests/test_sem.c)
target_include_directories(test_sem PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_sem PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_sem PRIVATE td3_sem)
add_test(NAME test_sem COMMAND test_sem)

add_executable(test_fileops tests/test_fileops.c)
target_include_directories(test_fileops PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_fileops PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_fileops PRIVATE td3_sem)
add_test(NAME test_fileops COMMAND test_fileops)

add_executable(test_history tests/test_history.c)
target_include_directories(test_history PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")
target_compile_options(test_history PRIVATE ${TD3_WARNINGS})
target_link_libraries(test_history PRIVATE td3_core)
add_test(NAME test_history COMMAND test_history)
