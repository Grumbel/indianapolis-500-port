# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.16)
project(indianapolis500 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(CTest)
include(GNUInstallDirs)
find_package(SDL2 REQUIRED)
find_package(ZLIB REQUIRED)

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
  src/game/world.cpp)
target_link_libraries(game PUBLIC amiga)
target_compile_options(game PRIVATE -Wall -Wextra)

add_executable(indy500 src/main.cpp src/gl/renderer.cpp src/gl/vr.cpp)
target_include_directories(indy500 PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(indy500 PRIVATE -Wall -Wextra)
target_link_libraries(indy500 PRIVATE game ${SDL2_LIBRARIES})

# Headsets (--vr), where the OpenXR loader is installed.
find_package(OpenXR CONFIG QUIET)
option(INDY500_OPENXR "Support headsets through OpenXR" ${OpenXR_FOUND})
if(INDY500_OPENXR)
  find_package(OpenXR CONFIG REQUIRED)
  target_compile_definitions(indy500 PRIVATE INDY500_OPENXR=1)
  target_link_libraries(indy500 PRIVATE OpenXR::openxr_loader ${CMAKE_DL_LIBS})
endif()
message(STATUS "OpenXR (--vr): ${INDY500_OPENXR}")

install(TARGETS indy500 DESTINATION ${CMAKE_INSTALL_BINDIR})

if(BUILD_TESTING)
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
endif()
