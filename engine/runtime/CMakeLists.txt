# ntr runtime: services for recompiled ARM9 code on top of the melonDS core.
add_library(ntr_runtime STATIC
  src/runtime.cpp
  src/swi.cpp
  src/nitro.cpp
  src/fiber.cpp
  src/gx_match.cpp
  src/gx_stream.cpp
  src/melon_platform.cpp
  src/savestate.cpp)
# (gl_between.cpp is the GL renderer's frame interpolation: it names GLRenderer members and glad functions, and
# the OpenGL renderer is not built on Switch. The runtime never calls it there — display_rate is always off
# with the software renderer — so it is left out of the Switch library entirely.)
if(NOT PH_SWITCH)
  target_sources(ntr_runtime PRIVATE src/gl_between.cpp)
endif()
# Phase 1 deko3d renderer (DEKO3D-PHASE1-DESIGN-20261201.md): the DekoRenderer plus the vendored uam
# shader compiler, built always on Switch — the GPU-slot backend, not a build option. Slice 1
# replaced the spike's test pattern with the real 2D renderer (DekoRenderer2D engines + compositor
# + readback, deko_shaders.cpp owning the staged compile); Slice 2 added the 3D renderer.
# Never built on host (deko3d.h is Switch-only).
if(PH_SWITCH)
  add_subdirectory(third_party/uam)
  target_sources(ntr_runtime PRIVATE src/deko_renderer.cpp src/deko_renderer2d.cpp src/deko_renderer3d.cpp src/deko_shaders.cpp src/uam_c.cpp)
  target_include_directories(ntr_runtime PRIVATE third_party/uam)  # uam_api.h for uam_c.cpp
  # PH_DEKO_DEBUG links deko3d's validating debug library (slower; stops with a message on misuse).
  option(PH_DEKO_DEBUG "Link the deko3d debug library" OFF)
  target_link_libraries(ntr_runtime PRIVATE $<IF:$<BOOL:${PH_DEKO_DEBUG}>,deko3dd,deko3d>)
  # uamlib collides with libEGL.a at the final link: both define the same 545
  # Mesa GLSL-frontend symbols (555 multiple-definition errors, spike build
  # 2026-11-29 step 634/637), because the fork's Mesa presenter links EGL
  # while MKDD's deko3d-only presenter does not. Link a localized copy
  # instead of uamlib raw: partial-link the archive into one relocatable
  # object, localize every global symbol except the uam API, strip the
  # COMDAT group sections (see localize-uam.cmake), re-archive.
  # The ld -r step is load-bearing — a plain objcopy --localize-symbol on
  # the archive breaks uam's cross-object references (undefined at link, or
  # silently bound to EGL's Mesa at runtime); see
  # spikes/uam-symbol-fix/UAM-SYMBOL-FIX-DESIGN-20261129.md (host-proven).
  # The vendored uam tree itself is untouched, so it stays byte-identical
  # to MKDD's copy.
  # Tool fallbacks: CMAKE_LINKER needs CMake 3.29+ (top level needs 3.28);
  # -print-prog-name gives the same answer from the compiler driver.
  if(NOT CMAKE_LINKER)
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-prog-name=ld
      OUTPUT_VARIABLE CMAKE_LINKER OUTPUT_STRIP_TRAILING_WHITESPACE)
  endif()
  if(NOT CMAKE_OBJCOPY)
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-prog-name=objcopy
      OUTPUT_VARIABLE CMAKE_OBJCOPY OUTPUT_STRIP_TRAILING_WHITESPACE)
  endif()
  if(NOT CMAKE_NM)
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-prog-name=nm
      OUTPUT_VARIABLE CMAKE_NM OUTPUT_STRIP_TRAILING_WHITESPACE)
  endif()
  if(NOT CMAKE_READELF)
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-prog-name=readelf
      OUTPUT_VARIABLE CMAKE_READELF OUTPUT_STRIP_TRAILING_WHITESPACE)
  endif()
  set(UAM_LOCAL_ARCHIVE ${CMAKE_CURRENT_BINARY_DIR}/third_party/uam/libuamlib-local.a)
  add_custom_command(
    OUTPUT ${UAM_LOCAL_ARCHIVE}
    COMMAND ${CMAKE_COMMAND}
      -DLD=${CMAKE_LINKER} -DOBJCOPY=${CMAKE_OBJCOPY} -DAR=${CMAKE_AR} -DNM=${CMAKE_NM} -DREADELF=${CMAKE_READELF}
      -DINPUT=$<TARGET_FILE:uamlib> -DOUTPUT=${UAM_LOCAL_ARCHIVE}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/localize-uam.cmake
    DEPENDS uamlib ${CMAKE_CURRENT_SOURCE_DIR}/cmake/localize-uam.cmake
    COMMENT "Localizing uamlib symbols (Mesa/EGL collision fix)"
    VERBATIM)
  add_custom_target(uamlib-local DEPENDS ${UAM_LOCAL_ARCHIVE})
  target_link_libraries(ntr_runtime PRIVATE ${UAM_LOCAL_ARCHIVE})
  add_dependencies(ntr_runtime uamlib-local)
endif()
target_include_directories(ntr_runtime PUBLIC include PRIVATE src)
target_link_libraries(ntr_runtime PUBLIC melonds_core ntr_common)
