cmake_minimum_required(VERSION 3.20)
project(natiflink VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif ()
set(BUILD_SHARED_LIBS OFF)
find_package(PkgConfig REQUIRED)
find_package(OpenSSL REQUIRED)

# Bundled protobuf-c runtime (one file, BSD), so nothing has to be installed.
add_library(protobuf-c STATIC third_party/protobuf-c/protobuf-c.c)
target_include_directories(protobuf-c PUBLIC third_party)
set(PROTOBUF_C_FOUND TRUE)
set(PROTOBUF_C_INCLUDEDIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(PROTOBUF_C_LIBRARIES protobuf-c)
include_directories(SYSTEM ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

set(IHSLIB_SAMPLES OFF CACHE BOOL "" FORCE)
set(IHSLIB_CODEGEN OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/ihslib)
target_link_libraries(ihslib PUBLIC OpenSSL::Crypto)

pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET sdl3 libavcodec libavutil libswscale libva libva-drm libdrm egl glesv2 opus wayland-client)
# Reports when a frame really reached the screen.
pkg_get_variable(WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
set(PRESENTATION_XML ${WAYLAND_PROTOCOLS}/stable/presentation-time/presentation-time.xml)
add_custom_command(OUTPUT presentation-time.c presentation-time.h
        COMMAND ${WAYLAND_SCANNER} private-code ${PRESENTATION_XML} presentation-time.c
        COMMAND ${WAYLAND_SCANNER} client-header ${PRESENTATION_XML} presentation-time.h
        DEPENDS ${PRESENTATION_XML})
add_executable(natiflink src/main.c src/host.c src/video.c src/render.c src/audio.c src/input.c src/present.c
        ${CMAKE_CURRENT_BINARY_DIR}/presentation-time.c ${CMAKE_CURRENT_BINARY_DIR}/presentation-time.h)
target_include_directories(natiflink PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_compile_options(natiflink PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
target_link_libraries(natiflink PRIVATE ihslib ihslib-hid-sdl PkgConfig::DEPS m)

option(NATIFLINK_PROTOCOL_TESTS "Build IHSlib's own test suite" OFF)
if (NATIFLINK_PROTOCOL_TESTS)
    enable_testing()
    add_subdirectory(third_party/ihslib/tests ${CMAKE_CURRENT_BINARY_DIR}/ihslib-tests)
endif ()

option(NATIFLINK_FAKE_HOST "Build the simulated host used by tests/run.sh" OFF)
if (NATIFLINK_FAKE_HOST)
    add_executable(fakehost tests/fakehost.c)
    target_include_directories(fakehost PRIVATE third_party/ihslib/src)
    target_link_libraries(fakehost PRIVATE ihslib PkgConfig::DEPS m)
endif ()

# Application du menu : cmake --install build
configure_file(ui/natiflink.desktop.in natiflink-ui.desktop @ONLY)
install(TARGETS natiflink RUNTIME DESTINATION bin)
install(FILES ui/shell.qml ui/Bouton.qml ui/etat.py DESTINATION share/natiflink-ui)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/natiflink-ui.desktop DESTINATION share/applications)
install(FILES ui/natiflink.svg DESTINATION share/icons/hicolor/scalable/apps)
