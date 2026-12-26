cmake_minimum_required(VERSION 3.20)
project(nirimap VERSION 1.4.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_compile_options(-Wall -Wextra -Wpedantic)

find_package(PkgConfig REQUIRED)
find_package(nlohmann_json REQUIRED)

pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(GDK_PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(LIBRSVG REQUIRED IMPORTED_TARGET librsvg-2.0)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

if(NOT DEFINED WAYLAND_PROTOCOLS_DIR)
    if(DEFINED ENV{WAYLAND_PROTOCOLS_DIR})
        set(WAYLAND_PROTOCOLS_DIR "$ENV{WAYLAND_PROTOCOLS_DIR}")
    else()
        pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
    endif()
endif()

if(NOT DEFINED WLR_PROTOCOLS_DIR)
    if(DEFINED ENV{WLR_PROTOCOLS_DIR})
        set(WLR_PROTOCOLS_DIR "$ENV{WLR_PROTOCOLS_DIR}")
    else()
        pkg_get_variable(WLR_PROTOCOLS_DIR wlr-protocols pkgdatadir)
    endif()
endif()

set(PROTO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/protocols")
file(MAKE_DIRECTORY "${PROTO_GEN_DIR}")

function(generate_wayland_protocol XML_PATH BASE_NAME)
    set(HDR "${PROTO_GEN_DIR}/${BASE_NAME}-client-protocol.h")
    set(SRC "${PROTO_GEN_DIR}/${BASE_NAME}-protocol.c")
    add_custom_command(
        OUTPUT "${HDR}" "${SRC}"
        COMMAND "${WAYLAND_SCANNER}" client-header "${XML_PATH}" "${HDR}"
        COMMAND "${WAYLAND_SCANNER}" private-code "${XML_PATH}" "${SRC}"
        DEPENDS "${XML_PATH}"
        VERBATIM
    )
    set(GENERATED_PROTO_SOURCES ${GENERATED_PROTO_SOURCES} "${SRC}" PARENT_SCOPE)
    set(GENERATED_PROTO_HEADERS ${GENERATED_PROTO_HEADERS} "${HDR}" PARENT_SCOPE)
endfunction()

generate_wayland_protocol("${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml" "xdg-shell")
generate_wayland_protocol("${WLR_PROTOCOLS_DIR}/unstable/wlr-layer-shell-unstable-v1.xml" "wlr-layer-shell-unstable-v1")

# Крошечный CLI-клиент без GUI-зависимостей (для Mod+Tab и скриптов)
add_executable(nirimapctl src/ctl_main.cpp)
target_include_directories(nirimapctl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(nirimapctl PRIVATE $<$<CONFIG:Release>:-O2>)

# Основной демон nirimap
add_executable(nirimap
    src/main.cpp
    src/core/config.cpp
    src/model/app_info.cpp
    src/model/desktop_entries.cpp
    src/core/process_control.cpp
    src/model/window_card.cpp
    src/model/window_store.cpp
    src/model/workspace_row.cpp
    src/ipc/niri_ipc.cpp
    src/core/state_store.cpp
    src/ipc/ctl_server.cpp
    src/model/layout.cpp
    src/input/input.cpp
    src/input/input_anim.cpp
    src/input/input_bindings.cpp
    src/menu/radial_menu.cpp
    src/menu/list_menu.cpp
    src/ui/icon_cache.cpp
    src/ui/renderer.cpp
    src/ui/renderer_menus.cpp
    src/ui/shm_buffer.cpp
    src/ui/wayland_app.cpp
    ${GENERATED_PROTO_SOURCES}
    ${GENERATED_PROTO_HEADERS}
)

target_include_directories(nirimap PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${PROTO_GEN_DIR}"
)

target_compile_options(nirimap PRIVATE $<$<CONFIG:Release>:-O2>)

target_link_libraries(nirimap PRIVATE
    nlohmann_json::nlohmann_json
    PkgConfig::WAYLAND_CLIENT
    PkgConfig::XKBCOMMON
    PkgConfig::CAIRO
    PkgConfig::PANGOCAIRO
    PkgConfig::GDK_PIXBUF
    PkgConfig::LIBRSVG
)

install(TARGETS nirimap nirimapctl
    RUNTIME DESTINATION bin
)

install(FILES completions/nirimapctl.bash
    DESTINATION share/bash-completion/completions
    RENAME nirimapctl
)
