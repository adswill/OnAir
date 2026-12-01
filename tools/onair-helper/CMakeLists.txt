# OnAir helper: local WebSocket-to-socket bridge for the browser build of OnAir.
# Licence: the code under src/ is from Emscripten (MIT or NCSA, see LICENSE.emscripten), changed for OnAir.
cmake_minimum_required(VERSION 3.16)

project(onair-helper C CXX)

if (WIN32)
  add_definitions(-D_CRT_SECURE_NO_WARNINGS)
  if (MSVC)
    add_compile_options(/wd4200) # nonstandard zero-sized array (MSVC only; GCC would read /wd4200 as a file)
  endif()
else()
  add_compile_options(-Werror -Wall)
endif()

add_executable(onair-helper
  src/main.cpp
  src/websocket_to_posix_proxy.c
  src/sha1.cpp
  src/socket_registry.cpp
)

find_package(Threads REQUIRED)
target_link_libraries(onair-helper ${CMAKE_THREAD_LIBS_INIT})

if (WIN32)
  if (MSVC)
    target_link_libraries(onair-helper Ws2_32.lib)
  else()
    target_link_libraries(onair-helper ws2_32)
  endif()
endif()
