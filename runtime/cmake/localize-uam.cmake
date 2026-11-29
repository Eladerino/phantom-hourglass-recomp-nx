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
# (ld -r --whole-archive), localize EVERY global symbol except the uam API,
# strip the COMDAT group sections so the localized vtables no longer collide
# with EGL's groups at the final link, and re-archive. The ld -r step is
# load-bearing and is what a plain `objcopy --localize-symbol` on the archive
# gets wrong: localizing a symbol in one object leaves cross-object
# references to it undefined (link error) or, worse, silently bound to
# libEGL's copy (wrong Mesa at runtime) — both demonstrated on the host.
# After ld -r, all intra-uam references are resolved inside the merged
# object, so localizing is safe. Localizing everything (not just the 545
# colliding symbols) also covers the 1,242 weak symbols (vtables/typeinfo/
# inlines) that would otherwise be silently shared with EGL's copy.
#
# COMDAT step (rebuild-2, 2026-11-29): localizing alone is NOT enough.
# The merged object still carries uamlib's vtable sections in COMDAT groups
# (696 of them, e.g. group [_ZTV5ir_if]) with signatures IDENTICAL to EGL's
# groups. The linker keeps merged.o's (first) group and discards EGL's
# duplicate, but merged.o's copy is LOCAL after objcopy, so EGL's own
# references to those vtables (216 undefined-reference lines, 39 distinct
# symbols, ALL vtables) have no visible definition. Only vtables fail:
# vtables/typeinfo are COMDAT-grouped, while regular symbols resolve
# normally — which is also why the first spike build (global copies) linked
# fine. The fix is to strip the .group sections from the merged object
# after localizing: with no groups on uam's side there is nothing for the
# linker to dedup against, EGL's groups survive, and each side keeps its own
# vtable. The member sections survive the strip (verified on the host:
# objcopy clears their SHF_GROUP flag and keeps them as ordinary sections),
# and the strip is verified by the checks in step 5 below. Host-proven
# (spikes/comdat-fix/host-proof/, exps C1–C5): the strip links clean with
# each side using its own vtable (42/99) including virtual dispatch and
# dynamic_cast; the rename-group-signatures variant also links clean and is
# the documented fallback if the strip ever fails on the target toolchain.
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
#   cmake -DLD=<ld> -DOBJCOPY=<objcopy> -DAR=<ar> -DNM=<nm> -DREADELF=<readelf>
#         -DINPUT=<libuamlib.a> -DOUTPUT=<libuamlib-local.a>
#         -P runtime/cmake/localize-uam.cmake

cmake_minimum_required(VERSION 3.20)

foreach(var LD OBJCOPY AR NM READELF INPUT OUTPUT)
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

# 2. Localize list: every defined global in the merged object except the API.
# (API_SYMBOLS may be overridden with -D for testing; the default is the
# real uam API.)
if(NOT DEFINED API_SYMBOLS)
  set(API_SYMBOLS
    _ZN3uam4initEb
    _ZN3uam7compileENS_5StageEPKc
    _ZN3uam8shutdownEv)
endif()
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

# 3. Localize.
execute_process(
  COMMAND ${OBJCOPY} --localize-symbols=${LOCALIZE_FILE} "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: objcopy failed:\n${err}")
endif()

# 3b. COMDAT fix: strip the group sections so the localized vtables no
# longer collide with EGL's groups at the final link (see the header
# comment). objcopy clears the SHF_GROUP flag on the member sections and
# keeps them as ordinary sections — the vtables themselves survive; step 5
# verifies both facts.
#
# Count the vtables/typeinfos to survive by running nm on the merged
# object AFTER localization, with the same `d _ZTV` / `d _ZTI` filter step
# 5c uses on the output archive. The count must come from the merged
# object, NOT from the localize list: the list holds only symbols that
# were global before localization (145 _ZTV / 158 _ZTI on the real
# archive), while the merged object also holds vtables/typeinfos that were
# already local before localization (71 _ZTV / 71 _ZTI) — nm -g never
# lists those, so a list-based before-count is 71 short of the population
# 5c counts (216 _ZTV / 229 _ZTI), and the comparison can never pass
# (rebuild-3 failed exactly this way: "145 before, 216 after"). Counting
# the same population both sides — all local `d` symbols in the merged
# object, before the strip vs after — makes the check a real survival
# test. A zero before-count would pass vacuously, so it is a failure.
execute_process(
  COMMAND ${NM} "${MERGED}"
  OUTPUT_VARIABLE nm_merged RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: nm (merged object) failed:\n${err}")
endif()
string(REPLACE "\n" ";" nm_merged_lines "${nm_merged}")
set(n_vt_before 0)
set(n_ti_before 0)
foreach(line IN LISTS nm_merged_lines)
  string(REGEX MATCH "^[0-9a-fA-F]+ +d +_ZTV" vt_match "${line}")
  if(vt_match)
    math(EXPR n_vt_before "${n_vt_before} + 1")
  endif()
  string(REGEX MATCH "^[0-9a-fA-F]+ +d +_ZTI" ti_match "${line}")
  if(ti_match)
    math(EXPR n_ti_before "${n_ti_before} + 1")
  endif()
endforeach()
if(n_vt_before EQUAL 0 OR n_ti_before EQUAL 0)
  message(FATAL_ERROR "localize-uam: no vtables/typeinfos found in merged object (vtables ${n_vt_before}, typeinfos ${n_ti_before}) — refusing a vacuous survival check")
endif()
message(STATUS "localize-uam: stripping COMDAT groups (${n_vt_before} vtables, ${n_ti_before} typeinfos to survive)")
execute_process(
  COMMAND ${OBJCOPY} --remove-section .group "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: objcopy --remove-section .group failed:\n${err}")
endif()

# 4. Re-archive (single merged object; `ar s` writes the index).
execute_process(
  COMMAND ${AR} rcs "${OUTPUT}" "${MERGED}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: ar failed:\n${err}")
endif()

# 5. Verify: exactly the API symbols stay global in the output archive.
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

# 5b. Verify the COMDAT fix: no group sections may survive in the output.
# Any remaining group whose signature collides with EGL's would reproduce
# the rebuild-2 link failure (216 undefined vtable references).
execute_process(
  COMMAND ${READELF} -g "${OUTPUT}"
  OUTPUT_VARIABLE readelf_out RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: readelf failed:\n${err}")
endif()
string(REPLACE "\n" ";" readelf_lines "${readelf_out}")
set(n_groups 0)
foreach(line IN LISTS readelf_lines)
  if(line MATCHES "COMDAT group")
    math(EXPR n_groups "${n_groups} + 1")
  endif()
endforeach()
if(NOT n_groups EQUAL 0)
  message(FATAL_ERROR "localize-uam: ${n_groups} COMDAT group(s) survive in ${OUTPUT} (want 0)")
endif()

# 5c. Verify the strip did not drop the vtables/typeinfos with their groups:
# the local _ZTV/_ZTI counts in the output must equal the counts in the
# merged object after localization (captured before the strip in step 3b,
# with the identical nm filter) — same population both sides.
execute_process(
  COMMAND ${NM} "${OUTPUT}"
  OUTPUT_VARIABLE nm_all RESULT_VARIABLE rc ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "localize-uam: nm (all symbols) failed:\n${err}")
endif()
string(REPLACE "\n" ";" nm_all_lines "${nm_all}")
set(n_vt_after 0)
set(n_ti_after 0)
foreach(line IN LISTS nm_all_lines)
  string(REGEX MATCH "^[0-9a-fA-F]+ +d +_ZTV" vt_match "${line}")
  if(vt_match)
    math(EXPR n_vt_after "${n_vt_after} + 1")
  endif()
  string(REGEX MATCH "^[0-9a-fA-F]+ +d +_ZTI" ti_match "${line}")
  if(ti_match)
    math(EXPR n_ti_after "${n_ti_after} + 1")
  endif()
endforeach()
if(NOT n_vt_after EQUAL n_vt_before)
  message(FATAL_ERROR "localize-uam: vtable count changed across the group strip: ${n_vt_before} before, ${n_vt_after} after")
endif()
if(NOT n_ti_after EQUAL n_ti_before)
  message(FATAL_ERROR "localize-uam: typeinfo count changed across the group strip: ${n_ti_before} before, ${n_ti_after} after")
endif()
message(STATUS "localize-uam: ${OUTPUT} OK (${n_localize} symbols localized, API global, 0 COMDAT groups, ${n_vt_after} vtables + ${n_ti_after} typeinfos intact)")
