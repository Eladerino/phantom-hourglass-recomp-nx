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
# Phase 0 deko3d spike, route (B) (PHASE0-SPIKE-PLAN.md §4): the DekoRenderer plus the vendored uam
# shader compiler, built only when the build is configured with -DPH_DEKO_SPIKE=ON (Switch only).
# (Deviation from the plan's §1.2 letter, which compiles deko_renderer.cpp under if(PH_SWITCH) and
# gates only the define: gating the sources and the uam build here too keeps the default Switch build
# byte-identical — no deko3d/uam code, no extra link deps — and the spike remains one -D flag away.
# The define is PRIVATE to ntr_runtime: only runtime.cpp and deko_renderer.cpp see it.)
option(PH_DEKO_SPIKE "Build the Phase 0 deko3d spike renderer (Switch only)" OFF)
if(PH_DEKO_SPIKE)
  if(NOT PH_SWITCH)
    message(FATAL_ERROR "PH_DEKO_SPIKE needs the Switch build (configure with the switch preset)")
  endif()
  add_subdirectory(third_party/uam)
  target_sources(ntr_runtime PRIVATE src/deko_renderer.cpp src/uam_c.cpp)
  target_include_directories(ntr_runtime PRIVATE third_party/uam)  # uam_api.h for uam_c.cpp
  target_link_libraries(ntr_runtime PRIVATE deko3d uamlib)
  target_compile_definitions(ntr_runtime PRIVATE PH_DEKO_SPIKE)
endif()
target_include_directories(ntr_runtime PUBLIC include PRIVATE src)
target_link_libraries(ntr_runtime PUBLIC melonds_core ntr_common)
