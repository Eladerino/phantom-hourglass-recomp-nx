# Phantom Hourglass: the recompiled game (ph_game, from the player's ROM) and the program (PhantomHourglass).
# PH_CONFIG_CODE is selected and validated from scripts/game.json by the root project.
# The engine's frontend files (engine/frontend/src), shared by the games; this folder's src/ is the game's own.
set(NTR_ENGINE_SRC ${NTR_ENGINE_DIR}/frontend/src)
set(PH_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/config/${PH_CONFIG_CODE})
if(PH_ROM)
  message(STATUS "Phantom Hourglass config: ${PH_CONFIG_CODE} (${PH_CONFIG})")
endif()
# The version and commit the program shows (menu header, window title): "v0.1.0 (abc1234)", "-dirty" with local changes.
execute_process(COMMAND git rev-parse --short=7 HEAD WORKING_DIRECTORY ${NTR_REPO_DIR}
                OUTPUT_VARIABLE PH_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${NTR_REPO_DIR}
                OUTPUT_VARIABLE PH_GIT_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT PH_GIT_COMMIT)
  set(PH_GIT_COMMIT "unknown")
elseif(PH_GIT_DIRTY)
  string(APPEND PH_GIT_COMMIT "-dirty")
endif()
# CI passes -DPH_VERSION from the release tag (v0.2.1 -> 0.2.1), so the exe says what the Release says; local builds
# show the project's version.
set(PH_VERSION "${PROJECT_VERSION}" CACHE STRING "Version the program shows (CI: the release tag)")
set(PH_BUILD_LABEL "v${PH_VERSION} (${PH_GIT_COMMIT})")

# The game's identity for the engine's frontend files (engine/frontend/src/game_info.hpp.in -> generated/game_info.hpp),
# scripts/game.json: title, log tag, repository, and the app package (JNI names, module file names).
string(JSON NTR_GAME_TITLE GET "${PH_GAME_METADATA}" name)
string(JSON NTR_LOG_TAG GET "${PH_GAME_METADATA}" logTag)
string(JSON NTR_REPORT_REPO GET "${PH_GAME_METADATA}" github)
string(JSON ntr_package GET "${PH_GAME_METADATA}" package)
string(REGEX REPLACE "^.*[.]" "" NTR_GAME_SHORT "${ntr_package}")      # com.phrecomp.ph -> ph
configure_file(${NTR_ENGINE_SRC}/game_info.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/game_info.hpp @ONLY)
include_directories(${CMAKE_CURRENT_BINARY_DIR}/generated)
if(EXISTS ${NTR_REPO_DIR}/.git)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${NTR_REPO_DIR}/.git)
endif()

# Embedded HD font (Inter Bold, SIL OFL 1.1) for optional vector text rendering.
set(PH_HD_FONT_SRC ${CMAKE_CURRENT_BINARY_DIR}/hd_font_data.cpp)
add_custom_command(
  OUTPUT ${PH_HD_FONT_SRC}
  COMMAND ${CMAKE_COMMAND}
          -D INPUT=${NTR_ENGINE_DIR}/frontend/res/fonts/Inter-Bold.ttf
          -D OUTPUT=${PH_HD_FONT_SRC} -D NS=ph
          -P ${NTR_ENGINE_DIR}/cmake/EmbedFont.cmake
  DEPENDS ${NTR_ENGINE_DIR}/frontend/res/fonts/Inter-Bold.ttf ${NTR_ENGINE_DIR}/cmake/EmbedFont.cmake
  COMMENT "Embedding HD font (Inter-Bold.ttf)"
  VERBATIM)

# ---- Android: the game's C comes from a PC build (recomp_generated), compiled here for the phone ----
if(ANDROID)
  set(PH_GENERATED_DIR "" CACHE PATH "The recomp_generated folder of a PC build (scripts/build.py build --generate-only)")
  if(PH_SHELL)
    # The shell APK: no game inside. libphbuild = the recompiler + TinyCC (LGPL, kept in its own library), which build
    # files/game/libph_game.so on the phone from the player's ROM (android_build.cpp).
    set(TCC_DIR ${NTR_ENGINE_DIR}/third_party/tinycc)
    add_library(phbuild SHARED ${NTR_ENGINE_SRC}/android_build.cpp ${NTR_ENGINE_SRC}/game_builder.cpp src/ph_game.cpp ${TCC_DIR}/libtcc.c)
    set_source_files_properties(${TCC_DIR}/libtcc.c PROPERTIES COMPILE_OPTIONS "-w" COMPILE_DEFINITIONS "ONE_SOURCE=1")
    target_include_directories(phbuild PRIVATE src ${NTR_ENGINE_SRC} ${TCC_DIR}/config/android ${TCC_DIR})
    target_compile_options(phbuild PRIVATE -O2)
    target_link_libraries(phbuild PRIVATE ntr_recomp ntr_common log)
  elseif(NOT EXISTS "${PH_GENERATED_DIR}/func_table.c")
    message(FATAL_ERROR "PH_GENERATED_DIR must be a PC build's recomp_generated folder (run scripts/build.py build --generate-only first)")
  endif()
  if(NOT PH_SHELL)
    file(GLOB PH_GEN_SHARDS CONFIGURE_DEPENDS "${PH_GENERATED_DIR}/funcs_*.c")
    add_library(ph_game SHARED ${PH_GENERATED_DIR}/func_table.c ${PH_GEN_SHARDS})
    target_include_directories(ph_game PRIVATE ${PH_GENERATED_DIR} ${NTR_ENGINE_DIR}/runtime/include)
    target_compile_definitions(ph_game PRIVATE NTR_GAME_MODULE=1)
    set_target_properties(ph_game PROPERTIES C_VISIBILITY_PRESET hidden)
    target_compile_options(ph_game PRIVATE -w -ffreestanding -fno-stack-protector -O2)
    target_link_options(ph_game PRIVATE -nostdlib)
  endif()

  # SDL's Android activity loads the program as libmain.so and calls its SDL_main.
  add_library(main SHARED src/main.cpp ${NTR_ENGINE_SRC}/game_module.cpp src/ph_game.cpp src/ph_hooks.cpp src/ph_stick.cpp src/ph_temple.cpp src/ph_warp.cpp src/ph_dev.cpp ${NTR_ENGINE_SRC}/dev_menu.cpp ${NTR_ENGINE_SRC}/save_sink.cpp ${NTR_ENGINE_SRC}/dev_save.cpp ${NTR_ENGINE_SRC}/dev_states.cpp src/ph_text.cpp
              ${PH_HD_FONT_SRC} ${NTR_ENGINE_SRC}/png.cpp ${NTR_ENGINE_SRC}/android_bridge.cpp ${NTR_ENGINE_SRC}/pad_input.cpp ${NTR_ENGINE_SRC}/second_display.cpp ${NTR_ENGINE_SRC}/gl_present.cpp ${NTR_ENGINE_SRC}/gles_compat.cpp
              src/achievements.cpp ${NTR_ENGINE_SRC}/log_file.cpp ${NTR_ENGINE_SRC}/perf_log.cpp ${NTR_ENGINE_SRC}/cpu_info.cpp ${NTR_ENGINE_SRC}/button_map.cpp ${NTR_ENGINE_SRC}/touch_seq.cpp ${NTR_ENGINE_SRC}/aim_hud.cpp ${NTR_ENGINE_SRC}/stroke.cpp ${NTR_ENGINE_SRC}/item_aim.cpp ${NTR_ENGINE_SRC}/vehicle_input.cpp ${NTR_ENGINE_SRC}/touch_zones.cpp ${NTR_ENGINE_SRC}/vehicle_binds.cpp src/ph_actions.cpp src/ph_aim.cpp src/ph_boat.cpp src/ph_pad_hooks.cpp)
  target_include_directories(main PRIVATE src ${NTR_ENGINE_SRC} ${NTR_ENGINE_DIR}/third_party/stb)
  ntr_dev_save(main)  # (developer builds: a save for the dev sandbox, cmake/DevSave.cmake)
  target_compile_options(main PRIVATE -O2)
  target_link_libraries(main PRIVATE ntr_runtime ntr_common SDL3::SDL3-static android log EGL
                        "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core>")
  if(NOT PH_SHELL)
    add_dependencies(main ph_game)
  endif()
  return()
endif()

# ---- Switch: the game's C comes from a PC build (recomp_generated), linked statically into the NRO ----
# From ph-switch-builder/builder/switch-fork-skeleton/patches/04-frontend-cmake-switch.snippet.
# UNPROVEN -- no devkitA64 compile was run. SDL3 must come from devkitPro's
# `switch-sdl-3.4` branch (see third_party/CMakeLists.txt TODO); do not use
# the stock FetchContent release-3.4.18 for Switch. -O1 for the game module
# is deliberate (upstream default; the generated C is huge). PH_GENERATED_DIR
# is the host build's recomp_generated/ (the builder passes it:
# cmake --preset switch -DPH_GENERATED_DIR=<build/release/recomp_generated>).
# The `switch` preset must define PH_SWITCH so this branch is taken; the
# top-level CMakeLists.txt must not try to build ntr-recomp with the
# devkitA64 compiler (host tool -- build it with the host presets first, as
# the Android flow does).
if(PH_SWITCH)
  set(PH_GENERATED_DIR "" CACHE PATH "The recomp_generated folder of a PC build (Build-PhantomHourglass-Switch step 4)")
  if(NOT EXISTS "${PH_GENERATED_DIR}/func_table.c")
    message(FATAL_ERROR "PH_GENERATED_DIR must be a PC build's recomp_generated folder (run the builder's host steps first)")
  endif()
  file(GLOB PH_GEN_SHARDS CONFIGURE_DEPENDS "${PH_GENERATED_DIR}/funcs_*.c")
  add_library(ph_game STATIC ${PH_GENERATED_DIR}/func_table.c ${PH_GEN_SHARDS})
  target_include_directories(ph_game PRIVATE ${PH_GENERATED_DIR} ${NTR_ENGINE_DIR}/runtime/include)
  target_compile_definitions(ph_game PRIVATE NTR_GAME_MODULE=1)
  set_target_properties(ph_game PROPERTIES C_VISIBILITY_PRESET hidden)
  target_compile_options(ph_game PRIVATE -w -ffreestanding -fno-stack-protector -O2)
  # (Switch: -O2 for the game module, an A/B against the Phase L probe numbers (emu median 28.74
  # ms/f, arm9 ~3.4) — upstream's fast build uses -O2 (pc_optimizer.cpp) while the fork kept the
  # deliberate -O1 default for build time/memory on 65 files / 76 MB of C. If the flight shows no
  # gain, or the LOQ build gets much slower/heavier, revert this line to -O1.)
  # NOTE: no -nostdlib link option here -- the static archive is linked into
  # the NRO by the program target below; verify against the devkitA64 link
  # before assuming the Android -nostdlib behaviour carries over.

  # (Switch: the real presenter, src/switch_present.cpp — Mesa GLES through SDL3-nx's EGL context. The
  # software renderer's two 256x192 frames are uploaded as a 2-layer array texture and drawn as quads, the
  # same ES 3.0 shaders as the phone's presenter. No glad: libnx has no <dlfcn.h>, and glad.c is gated out
  # of the Switch build — switch-mesa's libGLESv2 provides the entry points as linkable symbols instead.
  # libGLESv2 is listed BEFORE SDL3::SDL3-static: it needs libglapi, which reaches the link through
  # SDL3-static's private dependencies. The GLES3 headers and the library are found the same way SDL's own
  # configure finds EGL — through the toolchain's find root paths (devkitPro portlibs).)
  find_path(PH_GLES3_INCLUDE GLES3/gl3.h)
  if(NOT PH_GLES3_INCLUDE)
    message(FATAL_ERROR "GLES3/gl3.h not found (switch-mesa is required for the Switch presenter)")
  endif()
  find_library(PH_GLESv2_LIB GLESv2)
  if(NOT PH_GLESv2_LIB)
    message(FATAL_ERROR "libGLESv2 not found (switch-mesa is required for the Switch presenter)")
  endif()
  # (The engine's shared frontend files come from engine/frontend/src since the Phantom Tracks layout; the
  # Switch presenter switch_present.cpp lives there too, in place of gl_present.cpp.)
  # (The same sources as the PC program below, with switch_present.cpp in place of gl_present.cpp.)
  add_executable(ph-recomp src/main.cpp ${NTR_ENGINE_SRC}/pad_input.cpp ${NTR_ENGINE_SRC}/game_module.cpp src/ph_game.cpp
               src/ph_hooks.cpp src/ph_stick.cpp src/ph_temple.cpp src/ph_warp.cpp src/ph_dev.cpp ${NTR_ENGINE_SRC}/dev_menu.cpp
               ${NTR_ENGINE_SRC}/save_sink.cpp ${NTR_ENGINE_SRC}/dev_save.cpp ${NTR_ENGINE_SRC}/dev_states.cpp src/ph_text.cpp
               ${PH_HD_FONT_SRC} ${NTR_ENGINE_SRC}/png.cpp ${NTR_ENGINE_SRC}/switch_present.cpp src/menu.cpp src/achievements.cpp
               ${NTR_ENGINE_SRC}/log_file.cpp ${NTR_ENGINE_SRC}/perf_log.cpp ${NTR_ENGINE_SRC}/bug_report.cpp
               ${NTR_ENGINE_SRC}/cpu_info.cpp ${NTR_ENGINE_SRC}/button_map.cpp ${NTR_ENGINE_SRC}/touch_seq.cpp
               ${NTR_ENGINE_SRC}/aim_hud.cpp ${NTR_ENGINE_SRC}/stroke.cpp ${NTR_ENGINE_SRC}/item_aim.cpp
               ${NTR_ENGINE_SRC}/vehicle_input.cpp ${NTR_ENGINE_SRC}/touch_zones.cpp ${NTR_ENGINE_SRC}/vehicle_binds.cpp
               src/ph_actions.cpp src/ph_aim.cpp src/ph_boat.cpp src/ph_pad_hooks.cpp)
  ntr_dev_save(ph-recomp)  # (developer builds only: a no-op without NTR_DEV_SAVE_FILE)
  target_compile_definitions(ph-recomp PRIVATE "PH_BUILD_LABEL=\"${PH_BUILD_LABEL}\"" "NTR_BUILD_LABEL=\"${PH_BUILD_LABEL}\"")
  target_include_directories(ph-recomp PRIVATE src ${NTR_ENGINE_SRC} ${NTR_ENGINE_DIR}/third_party/stb ${PH_GLES3_INCLUDE})
  target_compile_options(ph-recomp PRIVATE -O2)
  target_link_libraries(ph-recomp PRIVATE ph_game ntr_runtime ntr_common ${PH_GLESv2_LIB} SDL3::SDL3-static nx)

  # ---- NRO packaging (Switch only) ----
  # elf2nro + nacptool are fatal if missing (Fulldex's rule: install
  # switch-dev with dkp-pacman). The .nro target runs on every build.
  # Icon: frontend/res/icon.jpg (256x256 JPEG, generated from the project's
  # own shape-drawn art by tools/gen_icon.py; override with -DPH_SWITCH_ICON).
  # No romfs for v1: the software renderer needs no shaders on the card.
  set(PH_SWITCH_ICON "${CMAKE_CURRENT_SOURCE_DIR}/res/icon.jpg" CACHE FILEPATH "256x256 JPEG icon for the Switch NRO")
  if(NOT EXISTS "${PH_SWITCH_ICON}")
    message(FATAL_ERROR "PH_SWITCH_ICON not found: ${PH_SWITCH_ICON} (generate it with tools/gen_icon.py)")
  endif()
  find_program(PH_ELF2NRO elf2nro PATHS "$ENV{DEVKITPRO}/tools/bin" NO_DEFAULT_PATH)
  find_program(PH_NACPTOOL nacptool PATHS "$ENV{DEVKITPRO}/tools/bin" NO_DEFAULT_PATH)
  if(NOT PH_ELF2NRO OR NOT PH_NACPTOOL)
    message(FATAL_ERROR "elf2nro/nacptool not found in $ENV{DEVKITPRO}/tools/bin (devkitPro switch-dev tools are required for the Switch NRO)")
  endif()
  add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nacp
    COMMAND ${PH_NACPTOOL} --create "Phantom Hourglass" "Eladerino" "0.2.0"
            ${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nacp
    COMMENT "Creating ph-recomp.nacp"
    VERBATIM)
  add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nro
    COMMAND ${PH_ELF2NRO} $<TARGET_FILE:ph-recomp>
            ${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nro
            --icon=${PH_SWITCH_ICON} --nacp=${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nacp
    DEPENDS ph-recomp ${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nacp ${PH_SWITCH_ICON}
    COMMENT "Packaging ph-recomp.nro"
    VERBATIM)
  add_custom_target(ph-recomp-nro ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/ph-recomp.nro)
  # Presenter: the real Mesa GLES presenter (src/switch_present.cpp) — the software renderer's frames are
  # drawn through SDL3-nx's EGL context. If GLES setup fails on hardware, it falls back to no display (the
  # old stub's behaviour) and the game still boots; the failure is logged to stderr.
  return()
endif()

# ---- the recompiled game: built only with PH_ROM (it is generated from the player's own ROM, never committed) ----
if(PH_ROM)
  set(PH_GEN_DIR ${CMAKE_BINARY_DIR}/recomp_generated)
  # ntr-recomp writes func_table.c and 64 shards funcs_000.c .. funcs_063.c (plus funcs.h).
  set(PH_GEN_SOURCES ${PH_GEN_DIR}/func_table.c)
  foreach(i RANGE 63)
    if(i LESS 10)
      set(n "00${i}")
    else()
      set(n "0${i}")
    endif()
    list(APPEND PH_GEN_SOURCES ${PH_GEN_DIR}/funcs_${n}.c)
  endforeach()

  add_custom_command(
    OUTPUT ${PH_GEN_SOURCES} ${PH_GEN_DIR}/funcs.h
    COMMAND ntr-recomp --rom "${PH_ROM}" --config "${PH_CONFIG}" --out "${PH_GEN_DIR}"
            --report "${CMAKE_BINARY_DIR}/recomp_report.txt"
    DEPENDS ntr-recomp ${PH_CONFIG}/functions.txt ${PH_CONFIG}/hooks.txt ${PH_CONFIG}/regions.txt "${PH_ROM}"
    COMMENT "Recompiling the game's code from your ROM"
    VERBATIM)
  # Only the C (what the Android build needs): cmake --build --preset release --target ph_generate
  add_custom_target(ph_generate DEPENDS ${PH_GEN_SOURCES} ${PH_GEN_DIR}/funcs.h)

  # A freestanding shared library: the runtime's services reach it through a table when it is loaded (ntr/recomp.h).
  add_library(ph_game MODULE ${PH_GEN_SOURCES})
  if(APPLE)
    set_target_properties(ph_game PROPERTIES SUFFIX ".dylib")
  endif()
  target_include_directories(ph_game PRIVATE ${PH_GEN_DIR} ${NTR_ENGINE_DIR}/runtime/include)
  target_compile_definitions(ph_game PRIVATE NTR_GAME_MODULE=1)
  set_target_properties(ph_game PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    C_VISIBILITY_PRESET hidden)
  set(PH_GAME_OPT "" CACHE STRING "Optimization flag for the recompiled game (default /O1 or -O1)")
  if(MSVC)
    if(NOT PH_GAME_OPT)
      set(PH_GAME_OPT /O1)
    endif()
    target_compile_options(ph_game PRIVATE /w /GS- /Zl ${PH_GAME_OPT})
    target_link_options(ph_game PRIVATE /NODEFAULTLIB /NOENTRY)
  else()
    if(NOT PH_GAME_OPT)
      set(PH_GAME_OPT -O1)
    endif()
    target_compile_options(ph_game PRIVATE -w -ffreestanding -fno-stack-protector ${PH_GAME_OPT})
    if(NOT APPLE)
      target_link_options(ph_game PRIVATE -nostdlib)
    endif()
  endif()
else()
  message(STATUS "PH_ROM not set: building the program only (it needs ph_game next to it to play)")
endif()

# ---- the program ----
add_executable(PhantomHourglass src/main.cpp ${NTR_ENGINE_SRC}/pad_input.cpp ${NTR_ENGINE_SRC}/game_module.cpp src/ph_game.cpp src/ph_hooks.cpp src/ph_stick.cpp src/ph_temple.cpp src/ph_warp.cpp src/ph_dev.cpp ${NTR_ENGINE_SRC}/dev_menu.cpp ${NTR_ENGINE_SRC}/save_sink.cpp ${NTR_ENGINE_SRC}/dev_save.cpp ${NTR_ENGINE_SRC}/dev_states.cpp src/ph_text.cpp
               ${PH_HD_FONT_SRC} ${NTR_ENGINE_SRC}/png.cpp ${NTR_ENGINE_SRC}/gl_present.cpp src/menu.cpp src/achievements.cpp
               ${NTR_ENGINE_SRC}/log_file.cpp ${NTR_ENGINE_SRC}/perf_log.cpp ${NTR_ENGINE_SRC}/bug_report.cpp ${NTR_ENGINE_SRC}/cpu_info.cpp ${NTR_ENGINE_SRC}/button_map.cpp ${NTR_ENGINE_SRC}/touch_seq.cpp ${NTR_ENGINE_SRC}/aim_hud.cpp ${NTR_ENGINE_SRC}/stroke.cpp ${NTR_ENGINE_SRC}/item_aim.cpp ${NTR_ENGINE_SRC}/vehicle_input.cpp ${NTR_ENGINE_SRC}/touch_zones.cpp ${NTR_ENGINE_SRC}/vehicle_binds.cpp src/ph_actions.cpp src/ph_aim.cpp src/ph_boat.cpp src/ph_pad_hooks.cpp)
target_compile_definitions(PhantomHourglass PRIVATE "PH_BUILD_LABEL=\"${PH_BUILD_LABEL}\"" "NTR_BUILD_LABEL=\"${PH_BUILD_LABEL}\"")
target_include_directories(PhantomHourglass PRIVATE src ${NTR_ENGINE_SRC} ${NTR_ENGINE_DIR}/third_party/stb)
set_target_properties(PhantomHourglass PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
ntr_dev_save(PhantomHourglass)  # (developer builds: a save for the dev sandbox, cmake/DevSave.cmake)
if(PH_ROM)
  add_dependencies(PhantomHourglass ph_game)  # (built together, next to the program)
endif()
target_link_libraries(PhantomHourglass PRIVATE ntr_runtime ntr_common SDL3::SDL3-static)

# ---- first-run setup: the program builds ph_game from the player's ROM itself (game_builder.cpp: the recompiler +
# TinyCC, LGPL), into the data folder. Its headers and the recompiler configs (both releases) are packed into the
# program. ----
option(NTR_RUNTIME_ONLY "Build lean runtime exe without embedded launcher/TinyCC/clang" OFF)
if((WIN32 OR (UNIX AND NOT APPLE)) AND NOT NTR_RUNTIME_ONLY)  # (Windows and desktop Linux; Android returned above)
  set(TCC_DIR ${NTR_ENGINE_DIR}/third_party/tinycc)
  target_sources(PhantomHourglass PRIVATE ${NTR_ENGINE_SRC}/game_builder.cpp ${NTR_ENGINE_SRC}/pc_launcher.cpp ${TCC_DIR}/libtcc.c)
  if(WIN32)
    target_sources(PhantomHourglass PRIVATE ${NTR_ENGINE_SRC}/win_pick.cpp)
    target_link_libraries(PhantomHourglass PRIVATE comdlg32)
    target_include_directories(PhantomHourglass PRIVATE ${TCC_DIR}/config/windows)
  else()
    target_include_directories(PhantomHourglass PRIVATE ${TCC_DIR}/config/linux)
  endif()
  set_source_files_properties(${TCC_DIR}/libtcc.c PROPERTIES COMPILE_OPTIONS "-w" COMPILE_DEFINITIONS "ONE_SOURCE=1")
  set_source_files_properties(${NTR_ENGINE_SRC}/game_builder.cpp PROPERTIES INCLUDE_DIRECTORIES "${TCC_DIR}")
  target_link_libraries(PhantomHourglass PRIVATE ntr_recomp)
  target_compile_definitions(PhantomHourglass PRIVATE PH_PC_SETUP=1)
  # The compiler's support files are packed into the exe (unpacked to the data folder only while building).
  set(PH_TOOLCHAIN_CPP ${CMAKE_CURRENT_BINARY_DIR}/embedded_toolchain_data.cpp)
  set(PH_CONFIG_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/config)
  file(GLOB_RECURSE PH_TOOLCHAIN_INPUTS CONFIGURE_DEPENDS ${TCC_DIR}/include/* ${TCC_DIR}/win32/lib/*
       ${NTR_ENGINE_DIR}/runtime/include/* ${PH_CONFIG_ROOT}/*)
  add_custom_command(OUTPUT ${PH_TOOLCHAIN_CPP}
    COMMAND ${CMAKE_COMMAND} -DOUT=${PH_TOOLCHAIN_CPP} -DTCC=${TCC_DIR} -DONDEVICE=${NTR_ENGINE_DIR}/tools/ondevice
            -DRT=${NTR_ENGINE_DIR}/runtime/include -DCFG=${PH_CONFIG_ROOT}
            -P ${NTR_ENGINE_DIR}/tools/embed_toolchain.cmake
    DEPENDS ${NTR_ENGINE_DIR}/tools/embed_toolchain.cmake ${PH_TOOLCHAIN_INPUTS}
            ${NTR_ENGINE_DIR}/tools/ondevice/stdint.h ${NTR_ENGINE_DIR}/tools/ondevice/string.h
            ${NTR_ENGINE_DIR}/tools/ondevice/dllstart.c
    VERBATIM)
  target_sources(PhantomHourglass PRIVATE ${NTR_ENGINE_SRC}/embedded_toolchain.cpp ${PH_TOOLCHAIN_CPP})
  set_source_files_properties(${PH_TOOLCHAIN_CPP} PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src;${NTR_ENGINE_SRC}")
  # The optimised build (pc_optimizer.cpp): clang + lld packed into the exe too. PH_PC_CLANG_DIR: a folder with
  # clang.exe, ld.lld.exe, their DLLs, libmsvcrt.a, dllstart.c and chkstk_ms.S (CI: build.yml).
  set(PH_DATA_NAME "" CACHE STRING "PC data folder name under %APPDATA%\\PH-Recomp (empty: PhantomHourglass; test builds: their own)")
  if(PH_DATA_NAME)
    target_compile_definitions(PhantomHourglass PRIVATE "PH_DATA_NAME=\"${PH_DATA_NAME}\"")
  endif()
  set(PH_PC_CLANG_DIR "" CACHE PATH "Folder with the clang + lld to pack into the exe for the optimised game build")
  if(PH_PC_CLANG_DIR)
    enable_language(ASM)
    set(PH_CLANG_OUT ${CMAKE_CURRENT_BINARY_DIR}/clang_pack)
    file(MAKE_DIRECTORY ${PH_CLANG_OUT})
    file(GLOB PH_CLANG_INPUTS CONFIGURE_DEPENDS ${PH_PC_CLANG_DIR}/*)
    add_custom_command(OUTPUT ${PH_CLANG_OUT}/clang_pack_index.cpp ${PH_CLANG_OUT}/clang_pack.S ${PH_CLANG_OUT}/clang_pack.bin
      COMMAND ${CMAKE_COMMAND} -DDIR=${PH_PC_CLANG_DIR} -DOUT=${PH_CLANG_OUT} -P ${NTR_ENGINE_DIR}/tools/embed_clang.cmake
      DEPENDS ${NTR_ENGINE_DIR}/tools/embed_clang.cmake ${PH_CLANG_INPUTS}
      VERBATIM)
    set_source_files_properties(${PH_CLANG_OUT}/clang_pack.S PROPERTIES OBJECT_DEPENDS ${PH_CLANG_OUT}/clang_pack.bin)
    set_source_files_properties(${PH_CLANG_OUT}/clang_pack_index.cpp PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src;${NTR_ENGINE_SRC}")
    target_sources(PhantomHourglass PRIVATE ${NTR_ENGINE_SRC}/pc_optimizer.cpp ${PH_CLANG_OUT}/clang_pack_index.cpp ${PH_CLANG_OUT}/clang_pack.S)
    target_compile_definitions(PhantomHourglass PRIVATE PH_PC_CLANG=1)
  endif()
endif()
if(NTR_GLES_SHADERS)  # (the gles-test preset: the phone's renderer, its ES shaders and gles_compat, on the PC)
  target_sources(PhantomHourglass PRIVATE ${NTR_ENGINE_SRC}/gles_compat.cpp)
  target_compile_definitions(PhantomHourglass PRIVATE NTR_GLES_TEST=1)
endif()
if(APPLE)
  # Apple's ld64 resolves circular dependencies between static libraries automatically.
  target_link_libraries(PhantomHourglass PRIVATE ntr_runtime melonds_core)
elseif(NOT MSVC)
  # melonDS calls the Platform:: functions ntr_runtime defines and ntr_runtime calls melonDS: rescan them (GNU ld).
  target_link_libraries(PhantomHourglass PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core>")
endif()
if(WIN32)
  enable_language(RC)
  target_sources(PhantomHourglass PRIVATE ${NTR_ENGINE_DIR}/frontend/app.rc)
  set_source_files_properties(${NTR_ENGINE_DIR}/frontend/app.rc PROPERTIES
    OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/res/app.ico INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(PhantomHourglass PRIVATE opengl32 user32 advapi32 shell32 ws2_32 iphlpapi)
  # A windowed program (no console window behind it); its output still goes to a redirected stdout/stderr.
  if(MSVC)
    target_link_options(PhantomHourglass PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
  else()
    target_link_options(PhantomHourglass PRIVATE -mwindows)
  endif()
endif()

include(${NTR_ENGINE_DIR}/cmake/InstallGame.cmake)
