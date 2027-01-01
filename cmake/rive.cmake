# Builds the parts of the Rive runtime we use: the path math and the Rive
# Renderer with its OpenGL backend. Rive ships premake scripts; this is the
# CMake equivalent of `rive_pls_renderer` for our subset.
# Rive's SIMD code needs Clang (clang-cl on Windows).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(RIVE "${rive-runtime_DIR_}")
set(RIVE_GEN "${CMAKE_BINARY_DIR}/rive_gen")
set(RIVE_SHADERS "${RIVE_GEN}/generated/shaders")

if(NOT EXISTS "${RIVE_SHADERS}/done.stamp")
  message(STATUS "Generating Rive shaders")
  file(MAKE_DIRECTORY "${RIVE_SHADERS}")
  file(GLOB shader_in RELATIVE "${RIVE}/renderer/src/shaders"
    "${RIVE}/renderer/src/shaders/*.glsl" "${RIVE}/renderer/src/shaders/*.vert"
    "${RIVE}/renderer/src/shaders/*.frag" "${RIVE}/renderer/src/shaders/*.comp")
  execute_process(
    COMMAND "${Python3_EXECUTABLE}" minify.py -p "${ply_DIR_}" -o "${RIVE_SHADERS}" ${shader_in}
    WORKING_DIRECTORY "${RIVE}/renderer/src/shaders" RESULT_VARIABLE rc OUTPUT_QUIET)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Rive shader generation failed")
  endif()
  file(TOUCH "${RIVE_SHADERS}/done.stamp")
endif()

file(GLOB rive_renderer_src "${RIVE}/renderer/src/*.cpp")
add_library(rive STATIC
  ${rive_renderer_src}
  ${RIVE}/src/renderer.cpp
  ${RIVE}/src/factory.cpp
  ${RIVE}/src/shapes/paint/color.cpp
  ${CMAKE_SOURCE_DIR}/cmake/rive_paint_outset.cpp
  ${RIVE}/src/math/aabb.cpp
  ${RIVE}/src/math/bezier_utils.cpp
  ${RIVE}/src/math/contour_measure.cpp
  ${RIVE}/src/math/path_measure.cpp
  ${RIVE}/src/math/mat2d.cpp
  ${RIVE}/src/math/mat2d_scale.cpp
  ${RIVE}/src/math/raw_path.cpp
  ${RIVE}/src/math/raw_path_utils.cpp
  ${RIVE}/src/math/rectangles_to_contour.cpp
  ${RIVE}/src/math/vec2d.cpp
  ${RIVE}/renderer/src/gl/gl_state.cpp
  ${RIVE}/renderer/src/gl/gl_utils.cpp
  ${RIVE}/renderer/src/gl/load_store_actions_ext.cpp
  ${RIVE}/renderer/src/gl/render_buffer_gl_impl.cpp
  ${RIVE}/renderer/src/gl/render_context_gl_impl.cpp
  ${RIVE}/renderer/src/gl/render_target_gl.cpp
  ${RIVE}/renderer/src/gl/pls_impl_webgl.cpp
  ${RIVE}/renderer/src/gl/pls_impl_rw_texture.cpp
  ${RIVE}/renderer/glad/src/egl.c
  ${RIVE}/renderer/glad/src/gles2.c
  ${RIVE}/renderer/glad/glad_custom.c)
target_include_directories(rive SYSTEM PUBLIC
  ${RIVE}/include ${RIVE}/renderer/include ${RIVE}/renderer/glad ${RIVE}/renderer/glad/include
  ${RIVE}/decoders/include)
target_include_directories(rive SYSTEM PRIVATE ${RIVE}/renderer/src ${RIVE_GEN})
# DEBUG/RELEASE change Rive's class layouts, so they must match in every target.
target_compile_definitions(rive PUBLIC
  RIVE_DESKTOP_GL $<$<CONFIG:Debug>:DEBUG> $<$<NOT:$<CONFIG:Debug>>:RELEASE NDEBUG>)
if(WIN32)
  target_compile_definitions(rive PUBLIC _USE_MATH_DEFINES NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
target_compile_features(rive PUBLIC cxx_std_20)
target_compile_options(rive PRIVATE -w)
