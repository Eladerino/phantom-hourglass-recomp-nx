# localize-uam.cmake — localize uamlib's symbols for the Phase 0 deko3d spike.
#
# Problem: the vendored uamlib (Mesa 19.0.8 GLSL frontend) and devkitPro's
# libEGL.a (Mesa 20.1.0-rc3) both define the same 545 Mesa symbols, so the
# final link fails with 555 multiple-definition errors (spike build
# 2026-11-29, step 634/637). --allow-multiple-definition is not a fix: one
# copy wins globally by link order, so one side runs the other's Mesa
# (proven on the host: with uamlib first, EGL's code calls uam's 19.0.8
# functions). -fvisibility=hidden and linker version scripts do not fix
# static multiple-definition errors at all (proven on the host).
#
# Fix: partial-link the whole archive into one relocatable object
# (ld -r --whole-archive), rename every weak symbol (vtables/typeinfo/
# inlines) to a uam-private name, localize EVERY global symbol except the
# uam API, and re-archive. The ld -r step is load-bearing and is what a plain
# `objcopy --localize-symbol` on the archive gets wrong: localizing a symbol
# in one object leaves cross-object references to it undefined (link error)
# or, worse, silently bound to libEGL's copy (wrong Mesa at runtime) — both
# demonstrated on the host. After ld -r, all intra-uam references are
# resolved inside the merged object, so localizing is safe. Localizing
# everything (not just the 545 colliding symbols) also covers the weak
# symbols (vtables/typeinfo/inlines) that would otherwise be silently
# shared with EGL's copy.
#
# The rename step is load-bearing too (Slice 0 link failure, 2026-12-01):
# vtables live in COMDAT groups whose signature is the vtable symbol, and
# localizing the signature does NOT free the name — ld records the group as
# seen and then discards libEGL.a's defining members' vtable sections as
# duplicates, while the kept (local) copy provides no global definition.
# The final link then fails with 216 undefined references, all "vtable
# for ir_*/ast_*/nv50_ir::*", even though ld extracts the defining members
# (proven with --trace). Renaming the weak symbols renames the group
# signatures, so uam's groups no longer claim the names and libEGL.a's
# copies define the globals; uam keeps its own (renamed, local) copies,
# so the two Mesas stay fully separate. The rename map is space-separated
# ("old new") — this objcopy rejects the "old=new" form (proven by probe).
# Test link with the renamed archive: exit 0, 0 undefined refs,
# 0 multiple-definition errors (2026-12-01).
#
# Keep-list (verified from the built archive with nm): the only symbols the
# rest of the build references (runtime/src/uam_c.cpp):
#   _ZN3uam4initEb                  uam::init(bool)
#   _ZN3uam7compileENS_5StageEPKc  uam::compile(uam::Stage, char const*)
#   _ZN3uam8shutdownEv              uam::shutdown() (uncalled today; public API, kept)
# uamlib is self-contained for Mesa: its only undefined symbols outside
# itself are libc/libm/libstdc++/pthread, so localization cannot starve it
# of anything it needs from EGL.
#
# Usage (invoked from runtime/CMakeLists.txt, spike builds only):
#   cmake -DLD=<ld> -DOBJCOPY=<objcopy> -DAR=<ar> -DNM=<nm>
#         -DINPUT=<libuamlib.a> -DOUTPUT=<libuamlib-local.a>
#         -P runtime/cmake/localize-uam.cmake

cmake_minimum_required(VERSION 3.20)

foreach(var LD OBJCOPY AR NM INPUT OUTPUT)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "localize-uam: -D${var}= is required")
  endif()
endforeach()

get_filename_component(OUT_DIR "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${OUT_DIR}")
set(MERGED "${OUT_DIR}/uamlib-merged.o")
set(LOCALIZE_FILE "${OUT_DIR}/uamlib-localize.txt")

# 1. Partial link: one relocatable object, all intra-uam references resolved.
execute_process(
  COMMAND ${LD} -r --whole-archive "${INPUT}" --no-whole-archive -o "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: ld -r failed:\n${err}")
endif()

# API symbols (may be overridden with -D for testing; the default is the
# real uam API). Defined here because both the rename step and the localize
# step need the list.
if(NOT DEFINED API_SYMBOLS)
  set(API_SYMBOLS
    _ZN3uam4initEb
    _ZN3uam7compileENS_5StageEPKc
    _ZN3uam8shutdownEv)
endif()

# 2. Rename every weak defined symbol (vtables/typeinfo/inlines) to a
# uam-private name ("<sym>__uam"). This renames the COMDAT group signatures
# (the signature is the symbol), so uam's groups stop claiming the vtable
# names and libEGL.a's defining members survive group dedup (see the header
# comment). The API symbols are strong globals, never weak, but are
# excluded explicitly as a safety net. The rename map is space-separated
# ("old new"): this objcopy rejects the "old=new" form.
set(RENAME_FILE "${OUT_DIR}/uamlib-rename.txt")
execute_process(
  COMMAND ${NM} --defined-only "${MERGED}"
  OUTPUT_VARIABLE nm_weak_out RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: nm (weak) failed:\n${err}")
endif()
string(REPLACE "\n" ";" nm_weak_lines "${nm_weak_out}")
set(RENAME_SYMS "")
foreach(line IN LISTS nm_weak_lines)
  string(REGEX MATCH "^[0-9a-fA-F]+ +([A-Za-z]) +([^ ]+)$" matched "${line}")
  if(matched)
    set(sym "${CMAKE_MATCH_2}")
    set(sym_type "${CMAKE_MATCH_1}")
    if(sym_type MATCHES "^[VWvw]$" AND NOT sym IN_LIST API_SYMBOLS)
      list(APPEND RENAME_SYMS "${sym}")
    endif()
  endif()
endforeach()
list(REMOVE_DUPLICATES RENAME_SYMS)
list(LENGTH RENAME_SYMS n_rename)
message(STATUS "localize-uam: renaming ${n_rename} weak symbols to uam-private names")
file(WRITE "${RENAME_FILE}" "")
foreach(s IN LISTS RENAME_SYMS)
  file(APPEND "${RENAME_FILE}" "${s} ${s}__uam\n")
endforeach()
execute_process(
  COMMAND ${OBJCOPY} --redefine-syms=${RENAME_FILE} "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: objcopy rename failed:\n${err}")
endif()

# 3. Localize list: every defined global in the merged object except the API.
# (Runs after the rename, so the list uses the renamed names.)
execute_process(
  COMMAND ${NM} -g --defined-only "${MERGED}"
  OUTPUT_VARIABLE nm_out RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: nm failed:\n${err}")
endif()
string(REPLACE "\n" ";" nm_lines "${nm_out}")
set(LOCALIZE_SYMS "")
set(FOUND_API "")
foreach(line IN LISTS nm_lines)
  string(REGEX MATCH "^[0-9a-fA-F]+ +([A-Za-z]) +([^ ]+)$" matched "${line}")
  if(matched)
    set(sym "${CMAKE_MATCH_2}")
    if(sym IN_LIST API_SYMBOLS)
      list(APPEND FOUND_API "${sym}")
    else()
      list(APPEND LOCALIZE_SYMS "${sym}")
    endif()
  endif()
endforeach()
list(REMOVE_DUPLICATES FOUND_API)
list(SORT FOUND_API)
list(SORT API_SYMBOLS)
if(NOT FOUND_API STREQUAL API_SYMBOLS)
  message(FATAL_ERROR "localize-uam: API symbols missing from merged object: found [${FOUND_API}], want [${API_SYMBOLS}]")
endif()
list(REMOVE_DUPLICATES LOCALIZE_SYMS)
list(LENGTH LOCALIZE_SYMS n_localize)
message(STATUS "localize-uam: localizing ${n_localize} symbols, keeping API global: ${FOUND_API}")
file(WRITE "${LOCALIZE_FILE}" "")
foreach(s IN LISTS LOCALIZE_SYMS)
  file(APPEND "${LOCALIZE_FILE}" "${s}\n")
endforeach()

# 4. Localize.
execute_process(
  COMMAND ${OBJCOPY} --localize-symbols=${LOCALIZE_FILE} "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: objcopy failed:\n${err}")
endif()

# 5. Re-archive (single merged object; `ar s` writes the index).
execute_process(
  COMMAND ${AR} rcs "${OUTPUT}" "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: ar failed:\n${err}")
endif()

# 6. Verify: exactly the API symbols stay global in the output archive.
list(LENGTH API_SYMBOLS n_api)
execute_process(
  COMMAND ${NM} -g --defined-only "${OUTPUT}"
  OUTPUT_VARIABLE nm_final RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: final nm failed:\n${err}")
endif()
string(REPLACE "\n" ";" nm_final_lines "${nm_final}")
set(final_globals 0)
foreach(line IN LISTS nm_final_lines)
  string(REGEX MATCH "^[0-9a-fA-F]+ +([A-Za-z]) +([^ ]+)$" matched "${line}")
  if(matched)
    math(EXPR final_globals "${final_globals} + 1")
    if(NOT CMAKE_MATCH_2 IN_LIST API_SYMBOLS)
      message(FATAL_ERROR "localize-uam: non-API symbol still global in ${OUTPUT}: ${CMAKE_MATCH_2}")
    endif()
  endif()
endforeach()
if(NOT final_globals EQUAL n_api)
  message(FATAL_ERROR "localize-uam: expected exactly ${n_api} global symbol(s) in ${OUTPUT}, found ${final_globals}")
endif()
message(STATUS "localize-uam: ${OUTPUT} OK (${n_localize} symbols localized, API global)")
