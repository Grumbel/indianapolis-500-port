# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.16)

# Source of truth: top-level VERSION (e.g. "0.1.0-dev"), or
# -DPROJECT_VERSION_FULL=... from packaging (Nix appends .<revCount>+g<rev>
# on a -dev version). project() only accepts a numeric version.
if(NOT DEFINED PROJECT_VERSION_FULL)
  file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" PROJECT_VERSION_FULL LIMIT_COUNT 1)
endif()
string(STRIP "${PROJECT_VERSION_FULL}" PROJECT_VERSION_FULL)
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)*" _project_version_cmake "${PROJECT_VERSION_FULL}")
if(NOT _project_version_cmake)
  message(FATAL_ERROR "VERSION must start with a numeric version, got '${PROJECT_VERSION_FULL}'")
endif()

project(indy89 VERSION ${_project_version_cmake} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(CTest)
include(GNUInstallDirs)

# OpenGL ES 3.0 instead of OpenGL 3.3. The shaders are the same 3.3 program
# with a GLSL ES 3.00 header: ES 2.0 has neither texture arrays, integer
# attributes, texelFetch nor a fragment depth. WebGL 2 and the R36S Mali-G31
# provide ES 3.0. Emscripten always uses it.
if(EMSCRIPTEN)
  set(INDY89_GLES_DEFAULT ON)
else()
  set(INDY89_GLES_DEFAULT OFF)
endif()
option(INDY89_GLES "Use OpenGL ES 3.0 instead of OpenGL 3.3" ${INDY89_GLES_DEFAULT})

if(EMSCRIPTEN)
  # SDL3 and zlib are static builds (see nix/wasm.nix). Emscripten's toolchain
  # limits find_*() to its sysroot, so the prefixes are used directly.
  # Include dir is the prefix include/, because sources use <SDL3/SDL.h>.
  if(NOT SDL3_ROOT OR NOT EXISTS "${SDL3_ROOT}/lib/libSDL3.a" OR NOT EXISTS "${SDL3_ROOT}/include/SDL3/SDL.h")
    message(FATAL_ERROR "Set SDL3_ROOT to a static SDL3 build with lib/libSDL3.a and include/SDL3/SDL.h")
  endif()
  if(NOT ZLIB_ROOT OR NOT EXISTS "${ZLIB_ROOT}/lib/libz.a")
    message(FATAL_ERROR "Set ZLIB_ROOT to a static zlib build with lib/libz.a")
  endif()
  set(SDL3_INCLUDE_DIRS "${SDL3_ROOT}/include")
  set(SDL3_LIBRARIES "${SDL3_ROOT}/lib/libSDL3.a")
  add_library(ZLIB::ZLIB STATIC IMPORTED)
  set_target_properties(ZLIB::ZLIB PROPERTIES IMPORTED_LOCATION "${ZLIB_ROOT}/lib/libz.a"
                        INTERFACE_INCLUDE_DIRECTORIES "${ZLIB_ROOT}/include")
  set(BUILD_TESTING OFF CACHE BOOL "No tests in the WebAssembly build" FORCE)
  set(INDY89_OPENXR OFF CACHE BOOL "No headsets in the WebAssembly build" FORCE)
elseif(NOT SDL3_LIBRARIES)
  # A cross build whose SDL3 is not a CMake package passes SDL3_INCLUDE_DIRS
  # and SDL3_LIBRARIES (see nix/r36s.nix).
  find_package(SDL3 REQUIRED CONFIG)
  set(SDL3_LIBRARIES SDL3::SDL3)
  find_package(ZLIB REQUIRED)
endif()
# main() is our own (SDL_MAIN_HANDLED). Do not link SDL3main: on Windows its
# startup calls WinMain.
if(NOT TARGET ZLIB::ZLIB)
  find_package(ZLIB REQUIRED)
endif()

add_library(amiga STATIC
  src/m68k/cpu.cpp
  src/amiga/blitter.cpp
  src/amiga/cia.cpp
  src/amiga/display.cpp
  src/amiga/floppy.cpp
  src/amiga/machine.cpp
  src/amiga/paula.cpp
  src/amiga/savestate.cpp)
target_include_directories(amiga PUBLIC src)
target_link_libraries(amiga PUBLIC ZLIB::ZLIB)
target_compile_options(amiga PRIVATE -Wall -Wextra)

add_library(game STATIC
  src/game/car_model.cpp
  src/game/controls.cpp
  src/game/locate.cpp
  src/game/scene.cpp
  src/game/timeline.cpp
  src/game/tire.cpp
  src/game/world.cpp)
target_link_libraries(game PUBLIC amiga)
target_compile_options(game PRIVATE -Wall -Wextra)

add_executable(indy89 src/main.cpp src/game_data.c src/user_dirs.c src/startup_report.c src/gl/renderer.cpp src/gl/vr.cpp)
target_include_directories(indy89 PRIVATE ${SDL3_INCLUDE_DIRS})
target_compile_options(indy89 PRIVATE -Wall -Wextra)
target_compile_definitions(indy89 PRIVATE INDY89_VERSION="${PROJECT_VERSION_FULL}")
target_link_libraries(indy89 PRIVATE game ${SDL3_LIBRARIES})
message(STATUS "indy89 ${PROJECT_VERSION_FULL}")
if(NOT EMSCRIPTEN)
  find_package(Threads REQUIRED)
  target_link_libraries(indy89 PRIVATE Threads::Threads)
endif()
if(INDY89_GLES)
  target_compile_definitions(indy89 PRIVATE INDY89_GLES=1)
  message(STATUS "OpenGL ES 3.0")
endif()
if(WIN32)
  enable_language(RC)
  configure_file(mk/windows/indy89.rc.in indy89.rc @ONLY)
  target_sources(indy89 PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/indy89.rc)
  # A console program, so a missing disk is reported. The GCC runtime linked
  # in; SDL3.dll still has to sit beside the exe.
  target_compile_definitions(indy89 PRIVATE _WIN32_WINNT=0x0601) # Windows 7 and later
  if(MINGW)
    # Console subsystem: a missing disk has to be readable in the terminal.
    target_link_options(indy89 PRIVATE -static-libgcc -static-libstdc++ -mconsole)
  endif()
endif()

# Headsets (--vr), where the OpenXR loader is installed.
find_package(OpenXR CONFIG QUIET)
option(INDY89_OPENXR "Support headsets through OpenXR" ${OpenXR_FOUND})
if(INDY89_OPENXR)
  find_package(OpenXR CONFIG REQUIRED)
  target_compile_definitions(indy89 PRIVATE INDY89_OPENXR=1)
  target_link_libraries(indy89 PRIVATE OpenXR::openxr_loader ${CMAKE_DL_LIBS})
  # SteamVR's proximity button and standby, for auto. The header is enough
  # at build time; the library loads the user's runtime.
  find_path(OPENVR_INCLUDE_DIR NAMES openvr/openvr.h)
  find_library(OPENVR_LIBRARY NAMES openvr_api)
  if(OPENVR_INCLUDE_DIR AND OPENVR_LIBRARY)
    target_include_directories(indy89 SYSTEM PRIVATE ${OPENVR_INCLUDE_DIR})
    target_compile_definitions(indy89 PRIVATE INDY89_OPENVR=1)
    target_link_libraries(indy89 PRIVATE ${OPENVR_LIBRARY})
  endif()
  message(STATUS "OpenVR proximity: ${OPENVR_LIBRARY}")
endif()
message(STATUS "OpenXR (--vr): ${INDY89_OPENXR}")

if(EMSCRIPTEN)
  # The web page: indy89.html (also as index.html) with its .js and .wasm.
  set_target_properties(indy89 PROPERTIES SUFFIX ".html")
  target_link_options(indy89 PRIVATE
    --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/mk/wasm/shell.html
    -sALLOW_MEMORY_GROWTH=1
    # Emscripten 6 makes growable memory a resizable ArrayBuffer, which
    # TextDecoder rejects (a blank page at startup); grow the classic way.
    -sGROWABLE_ARRAYBUFFERS=0
    -sFORCE_FILESYSTEM=1
    -lidbfs.js
    -sMIN_WEBGL_VERSION=2
    -sMAX_WEBGL_VERSION=2
    -sGL_ENABLE_GET_PROC_ADDRESS=1
    -sSTACK_SIZE=1048576
    -sINVOKE_RUN=0
    "-sEXPORTED_RUNTIME_METHODS=FS,callMain"
    -sENVIRONMENT=web)
  set_property(TARGET indy89 APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/mk/wasm/shell.html)
  set(_web ${CMAKE_CURRENT_BINARY_DIR}/indy89)
  install(FILES ${_web}.html ${_web}.js ${_web}.wasm DESTINATION .)
  install(FILES ${_web}.html DESTINATION . RENAME index.html)
else()
  install(TARGETS indy89 DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(BUILD_TESTING)
  add_test(NAME version
    COMMAND ${CMAKE_COMMAND} -DCMD=$<TARGET_FILE:indy89> -DEXPECTED=${PROJECT_VERSION_FULL}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_version.cmake)

  # 68000 conformance: build/cpu_sst <suite>/v1/*.json.bin
  add_executable(cpu_sst tests/cpu_sst.cpp)
  target_link_libraries(cpu_sst PRIVATE amiga)

  add_executable(floppy_test tests/floppy_test.cpp)
  target_link_libraries(floppy_test PRIVATE amiga)
  add_test(NAME floppy COMMAND floppy_test)

  add_executable(motion_test tests/motion_test.cpp)
  target_link_libraries(motion_test PRIVATE game)
  add_test(NAME motion COMMAND motion_test)

  add_executable(look_test tests/look_test.cpp)
  target_include_directories(look_test PRIVATE src)
  add_test(NAME look COMMAND look_test)

  add_executable(pad_test tests/pad_test.cpp)
  target_include_directories(pad_test PRIVATE src)
  add_test(NAME pad COMMAND pad_test)
endif()
