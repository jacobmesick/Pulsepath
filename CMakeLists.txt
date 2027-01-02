cmake_minimum_required(VERSION 3.24)
project(Pulsepath VERSION 0.8.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(PULSEPATH_SANITIZE "Build with address and undefined-behaviour checks" OFF)
if(PULSEPATH_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
if(MSVC)  # clang-cl: put the C++ runtime inside the .exe so it runs on any PC
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE)
  add_compile_options(/utf-8 /EHsc)
endif()
include(cmake/deps.cmake)
include(cmake/skia.cmake)

file(GLOB clipper_src "${Clipper2_DIR_}/CPP/Clipper2Lib/src/*.cpp")
file(GLOB core_src CONFIGURE_DEPENDS src/core/*.cpp src/core/*.h src/import/*.cpp src/import/*.h)
file(GLOB cdr_src CONFIGURE_DEPENDS third_party/libcdr/*.cpp)
add_library(pulsepath_core STATIC ${core_src} ${clipper_src} ${cdr_src})
set_source_files_properties(${cdr_src} PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(pulsepath_core PUBLIC src)
target_link_libraries(pulsepath_core PUBLIC skia)
target_include_directories(pulsepath_core SYSTEM PRIVATE "${Clipper2_DIR_}/CPP/Clipper2Lib/include" "${json_DIR_}/include" third_party/libcdr)

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE pulsepath_core)
add_test(NAME core COMMAND core_tests)
# Reads drawings and writes what PulsePath made of them as SVG, to compare with the originals.
add_executable(import_check tests/import_check.cpp)
target_link_libraries(import_check PRIVATE pulsepath_core)

# --- the program ---
set(GLFW_BUILD_DOCS OFF)
set(GLFW_BUILD_TESTS OFF)
set(GLFW_BUILD_EXAMPLES OFF)
set(GLFW_INSTALL OFF)
set(GLFW_BUILD_WAYLAND OFF)
add_subdirectory("${glfw_DIR_}" "${CMAKE_BINARY_DIR}/glfw" EXCLUDE_FROM_ALL)

set(FONT_HEADER "${CMAKE_BINARY_DIR}/gen/font_data.h")
add_custom_command(OUTPUT "${FONT_HEADER}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/cmake/embed.py" "${CMAKE_SOURCE_DIR}/assets/IBMPlexSansCondensed-Medium.ttf" "${FONT_HEADER}" font_data
  DEPENDS cmake/embed.py assets/IBMPlexSansCondensed-Medium.ttf)

set(WALLPAPER_HEADER "${CMAKE_BINARY_DIR}/gen/wallpaper_engine_js.h")
add_custom_command(OUTPUT "${WALLPAPER_HEADER}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/cmake/embed.py" "${CMAKE_SOURCE_DIR}/assets/wallpaper/engine.js" "${WALLPAPER_HEADER}" wallpaper_engine_js
  DEPENDS cmake/embed.py assets/wallpaper/engine.js)
add_test(NAME wallpaper_player_is_current COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/wallpaper_engine_js.py" check)

set(IMGUI "${imgui_DIR_}")
add_library(thirdparty STATIC
  ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/backends/imgui_impl_glfw.cpp ${IMGUI}/backends/imgui_impl_opengl3.cpp "${rtmidi_DIR_}/RtMidi.cpp")
target_include_directories(thirdparty SYSTEM PUBLIC ${IMGUI} ${IMGUI}/backends "${rtmidi_DIR_}" "${glfw_DIR_}/deps" "${miniaudio_DIR_}")
target_link_libraries(thirdparty PUBLIC glfw)
target_compile_options(thirdparty PRIVATE -w)
if(WIN32)
  target_compile_definitions(thirdparty PRIVATE __WINDOWS_MM__)
  target_link_libraries(thirdparty PUBLIC winmm opengl32 imm32 dwmapi comdlg32)
else()
  target_compile_definitions(thirdparty PRIVATE __LINUX_ALSA__)
  target_link_libraries(thirdparty PUBLIC asound dl pthread)
endif()

if(WIN32)
  file(GLOB spout_src "${Spout2_DIR_}/SPOUTSDK/SpoutGL/*.cpp")
  add_library(spout STATIC ${spout_src})
  target_include_directories(spout SYSTEM PUBLIC "${Spout2_DIR_}/SPOUTSDK/SpoutGL")
  target_compile_options(spout PRIVATE -w -msse4.1)
  if(NOT CMAKE_HOST_WIN32)  # Spout spells this header GL.h, which matters when building on Linux
    file(WRITE "${CMAKE_BINARY_DIR}/shim/GL/GL.h" "#include <GL/gl.h>\n")
    target_include_directories(spout SYSTEM PUBLIC "${CMAKE_BINARY_DIR}/shim")
  endif()
  target_link_libraries(spout PUBLIC opengl32 d3d9 d3d11 dxgi version winmm comctl32 shell32 advapi32 gdi32 ole32 uuid)
  # Receives one picture the way Resolume or OBS would. Used to check the output.
  add_executable(spout_receive tests/spout_receive.cpp)
  target_link_libraries(spout_receive PRIVATE spout thirdparty)
  # Plays a saved clip back the way a video player would, and checks picture, sound and timing.
  add_executable(clip_check tests/clip_check.cpp)
  target_link_libraries(clip_check PRIVATE pulsepath_core mfplat mfreadwrite mfuuid mf ole32 uuid)
endif()

file(GLOB app_src CONFIGURE_DEPENDS src/app/*.cpp src/app/*.h src/io/*.cpp src/io/*.h)
add_executable(PulsePath WIN32 ${app_src} "${FONT_HEADER}" "${WALLPAPER_HEADER}")
target_include_directories(PulsePath PRIVATE src src/app "${CMAKE_BINARY_DIR}/gen")
target_link_libraries(PulsePath PRIVATE pulsepath_core thirdparty)
if(WIN32)
  target_sources(PulsePath PRIVATE assets/icon.rc)  # GLFW looks for this one for the window
  target_link_libraries(PulsePath PRIVATE spout mfuuid strmiids ole32 uuid shell32 advapi32)
endif()
if(MSVC)
  target_sources(PulsePath PRIVATE assets/app.manifest)
  target_link_options(PulsePath PRIVATE /ENTRY:mainCRTStartup)
else()
  target_compile_options(PulsePath PRIVATE -Wall -Wno-missing-braces)
endif()
if(MINGW)
  target_sources(PulsePath PRIVATE assets/app.rc)
endif()
