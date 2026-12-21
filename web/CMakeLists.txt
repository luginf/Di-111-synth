# Di-111 web engine: the firmware core + munt with no JUCE, built natively (tests) and with
# Emscripten (the browser build). Not part of the plugin build.
#
#   native:  cmake -B /tmp/claude/web-native -S web && cmake --build /tmp/claude/web-native
#   wasm:    emcmake cmake -B /tmp/claude/web-wasm -S web && cmake --build /tmp/claude/web-wasm
cmake_minimum_required(VERSION 3.16)
project(Di111Web CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(libmt32emu_SHARED OFF CACHE BOOL "" FORCE)
set(libmt32emu_C_INTERFACE OFF CACHE BOOL "" FORCE)
set(libmt32emu_CPP_INTERFACE ON CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../munt/mt32emu" "${CMAKE_CURRENT_BINARY_DIR}/mt32emu_build" EXCLUDE_FROM_ALL)

set(PLUGIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../plugin")
add_library(d110_web_engine STATIC
    d110_web_engine.cpp
    ${PLUGIN_DIR}/Source/native/D110CoreNative.cpp
    ${PLUGIN_DIR}/Source/native/mcs96_cpu.cpp
    ${PLUGIN_DIR}/Source/native/d110_bus.cpp
    ${PLUGIN_DIR}/Source/native/msm6222b.cpp
    ${PLUGIN_DIR}/Source/native/ram_mirror.cpp)
target_include_directories(d110_web_engine PUBLIC ${PLUGIN_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(d110_web_engine PUBLIC MT32Emu::mt32emu)

# C API for the browser (d110_web_api.cpp). Native builds get it too, as a static lib for tests.
add_library(d110_web_api STATIC d110_web_api.cpp)
target_link_libraries(d110_web_api PUBLIC d110_web_engine)

# Renders a fixed MIDI script to a raw float file and prints its checksum: the same program
# runs natively and under node, and the two outputs are compared.
if(NOT EMSCRIPTEN)
  add_executable(d110_web_render render_test.cpp)
  target_link_libraries(d110_web_render PRIVATE d110_web_engine)
  add_executable(d110_web_stuck_probe stuck_probe.cpp)
  target_link_libraries(d110_web_stuck_probe PRIVATE d110_web_engine)
  add_executable(d110_web_poly4_probe poly4_probe.cpp)
  target_link_libraries(d110_web_poly4_probe PRIVATE d110_web_engine)
else()
  # The browser module: a library with no main(), driven through the exported C API.
  add_executable(d110_engine d110_web_api.cpp)
  target_link_libraries(d110_engine PRIVATE d110_web_engine)
  set(D110_EXPORTS "['_d110_create','_d110_destroy','_d110_set_data','_d110_start','_d110_error','_d110_midi','_d110_render','_d110_button','_d110_lcd','_d110_midi_lamp','_d110_get_ram','_malloc','_free']")
  target_link_options(d110_engine PRIVATE
      "-sEXPORTED_FUNCTIONS=${D110_EXPORTS}" "-sEXPORTED_RUNTIME_METHODS=['HEAPU8','HEAPF32','UTF8ToString']"
      -sMODULARIZE=1 -sEXPORT_NAME=createD110 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=67108864
      -sENVIRONMENT=web,worker,shell,node --no-entry)
endif()
