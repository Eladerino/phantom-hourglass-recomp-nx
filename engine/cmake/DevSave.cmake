# Developer builds: a save file of the developer's own, built into the game's program for the dev sandbox (the
# developer menu's "Load 100% Dev Save"; frontend/src/dev_save.hpp). The save is a build input from the developer's
# disk and is never committed; a release package must not have one.
#
#   cmake -DNTR_DEV_SAVE_FILE=/path/to/100.sav ...      or the environment: PH_DEV_SAVE / ST_DEV_SAVE (the game's prefix)
#
# Without either, the program has no save in it and reads <data>/dev/base.sav instead.
set(NTR_DEV_SAVE_FILE "" CACHE FILEPATH "Developer builds: a save file built into the program for the dev sandbox")

# ntr_dev_save(<target> [<prefix>]): adds the packed save and NTR_DEV_SAVE to a program that has
# frontend/src/dev_save.cpp. With a prefix (the suite, which builds both games: "ph", "st") the save comes from that
# game's environment variable only; NTR_DEV_SAVE_FILE is one game's.
function(ntr_dev_save target)
  set(save "${NTR_DEV_SAVE_FILE}")
  if(ARGC GREATER 1)
    set(NTR_GAME_PREFIX "${ARGV1}")
    string(TOUPPER "${ARGV1}" NTR_GAME_PREFIX_UPPER)
    set(save "")
  endif()
  if(NOT save AND DEFINED ENV{${NTR_GAME_PREFIX_UPPER}_DEV_SAVE})
    set(save "$ENV{${NTR_GAME_PREFIX_UPPER}_DEV_SAVE}")
  endif()
  if(NOT save)
    return()
  endif()
  if(FFCC_PACKAGE)
    message(FATAL_ERROR "A release package must not have a dev save in it (NTR_DEV_SAVE_FILE, ${NTR_GAME_PREFIX_UPPER}_DEV_SAVE)")
  endif()
  get_filename_component(save "${save}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
  if(NOT EXISTS "${save}")
    message(FATAL_ERROR "Dev save not found: ${save}")
  endif()
  find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
  set(out "${CMAKE_BINARY_DIR}/generated/dev_save_${NTR_GAME_PREFIX}_${target}.cpp")
  add_custom_command(
    OUTPUT "${out}"
    COMMAND ${Python3_EXECUTABLE} "${NTR_ENGINE_DIR}/tools/embed_dev_save.py" "${save}" --name ${NTR_GAME_PREFIX} --out "${out}"
    DEPENDS "${save}" "${NTR_ENGINE_DIR}/tools/embed_dev_save.py"
    COMMENT "Packing the dev sandbox's save (developer build)"
    VERBATIM)
  target_sources(${target} PRIVATE "${out}")
  target_compile_definitions(${target} PRIVATE NTR_DEV_SAVE=1)
  message(STATUS "Dev save: ${save} is built into ${target} (developer build: not for release)")
endfunction()
