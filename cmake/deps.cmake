# Every third-party library is pinned to an exact commit so builds are repeatable.
# To build offline, or against local checkouts, pass -DPULSEPATH_DEPS_DIR=<folder>
# holding: rive-runtime imgui glfw miniaudio rtmidi Clipper2 json ply Spout2
include(FetchContent)
set(PULSEPATH_DEPS_DIR "" CACHE PATH "Folder with local dependency checkouts (optional)")

function(pp_dep name repo ref)
  if(PULSEPATH_DEPS_DIR AND EXISTS "${PULSEPATH_DEPS_DIR}/${name}")
    set(${name}_DIR_ "${PULSEPATH_DEPS_DIR}/${name}" PARENT_SCOPE)
  else()
    string(TOLOWER "${name}" lname)
    FetchContent_Declare(${lname} URL "https://github.com/${repo}/archive/${ref}.tar.gz" SOURCE_SUBDIR _none_)
    FetchContent_MakeAvailable(${lname})
    set(${name}_DIR_ "${${lname}_SOURCE_DIR}" PARENT_SCOPE)
  endif()
endfunction()

pp_dep(rive-runtime rive-app/rive-runtime b54941983daf40b74ab4645605c107b55e20054d)
pp_dep(imgui ocornut/imgui b8287e786bd5003f5c9f6e41949a2bf9f66ed819)
pp_dep(glfw glfw/glfw 3.4)
pp_dep(miniaudio mackron/miniaudio 877ea4a7c2601c7b0f2a44e83dfac42e6470fea6)
pp_dep(rtmidi thestk/rtmidi f4b9e0451bcb398161727894243ea5cd81074615)
pp_dep(Clipper2 AngusJohnson/Clipper2 4be4655694d7e15e76ac6bfe9024fa534eed3428)
pp_dep(json nlohmann/json 15f84205c8907727c5ace3e77a79b8d0a8a7cda7)
pp_dep(ply dabeaz/ply 3.11)
if(WIN32)
  pp_dep(Spout2 leadedge/Spout2 2bd42d21cd1825b2fd61224d914c555e59545ab5)
endif()
