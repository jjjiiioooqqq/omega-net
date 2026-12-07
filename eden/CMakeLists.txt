cmake_minimum_required(VERSION 3.20)
project(EdenPlanetaryWorkbench VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(EDEN_BUILD_APP "Build the native SDL2/OpenGL workbench (EdenWorkbench)" ON)
option(EDEN_BUILD_TESTS "Build the headless verifier" ON)

find_package(Threads REQUIRED)

if(MSVC)
  add_compile_options(/W3 /permissive- /fp:precise)
else()
  # No fast-math and no FMA contraction: generation must be deterministic and portable.
  add_compile_options(-Wall -Wextra -Wno-unused-parameter -ffp-contract=off -fno-fast-math)
endif()

if(MINGW)
  # C99 printf family (%zu, %lld) instead of the old msvcrt one
  add_compile_definitions(__USE_MINGW_ANSI_STDIO=1)
  # Self-contained executables: no libstdc++/libgcc/winpthread DLLs to ship.
  set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static-libgcc -static-libstdc++ -static")
endif()

# ------------------------------------------------------------------ portable core
file(GLOB EDEN_CORE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/core/src/*.cpp)
add_library(eden_core STATIC ${EDEN_CORE_SRC})
target_include_directories(eden_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core/include ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(eden_core PUBLIC Threads::Threads)
if(MINGW)
  target_link_libraries(eden_core PUBLIC psapi)
endif()

# ------------------------------------------------------------------ Jolt Physics (MIT), local physics
file(GLOB_RECURSE JOLT_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/jolt/Jolt/*.cpp)
add_library(jolt STATIC ${JOLT_SRC})
target_include_directories(jolt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/jolt)
target_compile_definitions(jolt PUBLIC JPH_CROSS_PLATFORM_DETERMINISTIC JPH_OBJECT_LAYER_BITS=16)
if(NOT MSVC)
  target_compile_options(jolt PRIVATE -w -ffp-contract=off)
endif()
set_target_properties(jolt PROPERTIES POSITION_INDEPENDENT_CODE ON)

file(GLOB EDEN_PHYS_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/physics/src/*.cpp)
if(EDEN_PHYS_SRC)
  add_library(eden_physics STATIC ${EDEN_PHYS_SRC})
  target_include_directories(eden_physics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/physics/include)
  target_link_libraries(eden_physics PUBLIC eden_core jolt)
endif()

# ------------------------------------------------------------------ tools
add_executable(eden_cook tools/eden_cook.cpp)
target_link_libraries(eden_cook PRIVATE eden_core)

if(EDEN_BUILD_TESTS)
  file(GLOB EDEN_VERIFY_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp)
  if(EDEN_VERIFY_SRC)
    add_executable(eden_verify ${EDEN_VERIFY_SRC})
    target_link_libraries(eden_verify PRIVATE eden_core)
    if(TARGET eden_physics)
      target_link_libraries(eden_verify PRIVATE eden_physics)
      target_compile_definitions(eden_verify PRIVATE EDEN_HAS_PHYSICS=1)
    endif()
    if(MINGW)
      target_link_libraries(eden_verify PRIVATE psapi)
    endif()
  endif()
endif()

# ------------------------------------------------------------------ native workbench
if(EDEN_BUILD_APP)
  if(MINGW)
    set(SDL2_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sdl2-mingw)
    add_library(SDL2::SDL2 SHARED IMPORTED)
    set_target_properties(SDL2::SDL2 PROPERTIES
      IMPORTED_LOCATION ${SDL2_ROOT}/bin/SDL2.dll
      IMPORTED_IMPLIB ${SDL2_ROOT}/lib/libSDL2.dll.a
      INTERFACE_INCLUDE_DIRECTORIES "${SDL2_ROOT}/include;${SDL2_ROOT}/include/SDL2")
    add_library(SDL2::SDL2main STATIC IMPORTED)
    set_target_properties(SDL2::SDL2main PROPERTIES IMPORTED_LOCATION ${SDL2_ROOT}/lib/libSDL2main.a)
    set(EDEN_GL_LIBS opengl32)
  else()
    find_package(SDL2 REQUIRED)
    find_package(OpenGL REQUIRED)
    set(EDEN_GL_LIBS OpenGL::GL ${CMAKE_DL_LIBS})
  endif()
  set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
  add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
  target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
  target_link_libraries(imgui PUBLIC SDL2::SDL2)
  if(NOT MSVC)
    target_compile_options(imgui PRIVATE -w)
  endif()

  file(GLOB EDEN_APP_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/app/*.cpp)
  if(EDEN_APP_SRC)
    if(MINGW OR MSVC)
      add_executable(EdenWorkbench WIN32 ${EDEN_APP_SRC})  # GUI subsystem; main.cpp attaches to a parent console
    else()
      add_executable(EdenWorkbench ${EDEN_APP_SRC})
    endif()
    target_link_libraries(EdenWorkbench PRIVATE eden_core imgui ${EDEN_GL_LIBS})
    if(TARGET eden_physics)
      target_link_libraries(EdenWorkbench PRIVATE eden_physics)
    endif()
    if(MINGW)
      # same order as SDL's own link line (-lmingw32 -lSDL2main -lSDL2): WinMain comes from SDL2main
      target_link_libraries(EdenWorkbench PRIVATE mingw32 SDL2::SDL2main SDL2::SDL2 psapi)
    endif()
  endif()
endif()
