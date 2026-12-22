# SPDX-License-Identifier: GPL-3.0-or-later
#
# Fire Emblem: Fortune's Weave: lift the NSOs of the user's dump and build one static library per module.
#
#   scripts\build_game.cmd fefw                 (configure + build into work\build\fefw; NX_ROOT is the repository root)
#
#   bash scripts/build_game.sh fefw             (native Linux, from recomp/; archives are libfefw_<module>.a)
# Linux-only subset builds: configure with '-DFEFW_LIFT_MODULES=rtld;subsdk2', then build fefw_rtld and fefw_subsdk2
# (or fefw_modules for the whole subset). The default lists all six. Use a fresh build directory for the default full build.
#
# Inputs (read-only): <root>\game\dump\exefs\{main,sdk,subsdk0,subsdk1,subsdk2,rtld}; main must be the uncompressed NSO (the console's
# is ZBIC-compressed, which nxrecomp/nso.py does not read). Generated C++ goes to <root>\work\lift\fefw\<module>, build output to
# work\build\fefw: neither is ever committed. Targets: fefw_main, fefw_sdk, fefw_subsdk0, fefw_subsdk1, fefw_subsdk2, fefw_rtld
# (static libraries, each provides `nxmod_<name>`: ctx.h NxModule), `fefw_modules` builds all six, `fefw_link_check` links them.
cmake_minimum_required(VERSION 3.25)
project(fefw_lift C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/NxRecomp.cmake")

get_filename_component(FEFW_ROOT_DEFAULT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(FEFW_ROOT "${FEFW_ROOT_DEFAULT}" CACHE PATH "repository root (game/, work/)")
if(DEFINED NX_ROOT)
    get_filename_component(FEFW_ROOT "${NX_ROOT}" ABSOLUTE)
    set(FEFW_ROOT "${FEFW_ROOT}" CACHE PATH "repository root (game/, work/)" FORCE)
endif()
set(FEFW_EXEFS "${FEFW_ROOT}/game/dump/exefs" CACHE PATH "folder with the NSOs main (uncompressed), sdk, subsdk0-2, rtld")
set(FEFW_GEN "${FEFW_ROOT}/work/lift/fefw" CACHE PATH "where the generated sources go")
# translation units per module: about 45k instruction words each (docs/S1b.md)
set(FEFW_SHARDS_MAIN 153 CACHE STRING "translation units of main (6.89 M instruction words)")
set(FEFW_SHARDS_SDK 50 CACHE STRING "translation units of sdk (2.23 M)")
set(FEFW_SHARDS_SUBSDK0 5 CACHE STRING "translation units of subsdk0, dlss (233 k)")
set(FEFW_SHARDS_SUBSDK1 14 CACHE STRING "translation units of subsdk1, cuda (620 k)")
set(FEFW_SHARDS_SUBSDK2 3 CACHE STRING "translation units of subsdk2, movie (136 k)")
# The build of main (the first 20 bytes of its build ID): builds/<id>/ holds its hook sites and hot lists (config.py BUILDS). Read again
# whenever main changes, so another dump in the same folder takes its own build's files.
if(NOT EXISTS "${FEFW_EXEFS}/main")
  message(FATAL_ERROR "fefw: no main in ${FEFW_EXEFS}: copy the dump's ExeFS there first (tools/nso/prepare_exefs.py)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FEFW_EXEFS}/main")
file(READ "${FEFW_EXEFS}/main" FEFW_BUILD OFFSET 64 LIMIT 20 HEX)
string(TOUPPER "${FEFW_BUILD}" FEFW_BUILD)
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/builds/${FEFW_BUILD}/main.sites")
  message(FATAL_ERROR "fefw: main in ${FEFW_EXEFS} has build ID ${FEFW_BUILD}, which is not a supported build (recomp/games/fefw/config.py BUILDS)")
endif()
message(STATUS "fefw: main build ${FEFW_BUILD}")
# the build ID beside the libraries: the game build compiles fefw_hle.cpp for it (game-build/fefw/CMakeLists.txt)
# written only when it changes: the game build configures again when this file is newer (game-build/fefw/CMakeLists.txt)
set(_fefw_build_old "")
if(EXISTS "${CMAKE_BINARY_DIR}/main.build")
    file(STRINGS "${CMAKE_BINARY_DIR}/main.build" _fefw_build_old LIMIT_COUNT 1)
endif()
if(NOT _fefw_build_old STREQUAL FEFW_BUILD)
    file(WRITE "${CMAKE_BINARY_DIR}/main.build" "${FEFW_BUILD}\n")
endif()
# hook sites of main for this build; the launcher's Set up passes main.sites plus the installed mods' exefs/*.sites
# (launcher/src-tauri/src/setup.rs lift_sites_file). Not a cache entry: it follows the build of main (an older cache's entry is dropped).
unset(FEFW_SITES CACHE)
set(FEFW_SITES "${CMAKE_CURRENT_LIST_DIR}/builds/${FEFW_BUILD}/main.sites")
if(NOT "$ENV{FEFW_SITES}" STREQUAL "")
  set(FEFW_SITES "$ENV{FEFW_SITES}")  # this run only: a later build without it lifts with main.sites again
endif()
# a copy beside the libraries: the game build puts it next to Crest.exe as Crest.sites, the list the runtime checks
# hooks and mods' sites against (runtime/src/services/mods_dll.cpp)
configure_file("${FEFW_SITES}" "${CMAKE_BINARY_DIR}/main.sites" COPYONLY)
# The lifts run one at a time, each with FEFW_LIFT_JOBS processes, and every compile waits for the selected lifts (fefw_lift).
set(FEFW_LIFT_JOBS 10 CACHE STRING "lifter processes")
set_property(GLOBAL APPEND PROPERTY JOB_POOLS fefw_lift=1)

set(all_modules main sdk subsdk0 subsdk1 subsdk2 rtld)
set(selected_modules "${all_modules}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(FEFW_LIFT_MODULES "${all_modules}" CACHE STRING "semicolon-separated FEFW modules to lift and compile")
    if("${FEFW_LIFT_MODULES}" STREQUAL "")
        message(FATAL_ERROR "FEFW_LIFT_MODULES must select at least one of: ${all_modules}")
    endif()
    foreach(m IN LISTS FEFW_LIFT_MODULES)
        if(NOT m IN_LIST all_modules)
            message(FATAL_ERROR "Unknown FEFW module '${m}' in FEFW_LIFT_MODULES (choose from ${all_modules})")
        endif()
    endforeach()
    set(selected_modules "${FEFW_LIFT_MODULES}")
endif()

function(fefw_add_module name index base shards)
    if(NOT name IN_LIST selected_modules)
        return()
    endif()
    nxrecomp_add_module(fefw_${name} INPUT "${FEFW_EXEFS}/${name}" NAME ${name} INDEX ${index} BASE ${base}
                        GAME fefw SHARDS ${shards} JOBS ${FEFW_LIFT_JOBS} JOB_POOL fefw_lift
                        OUTDIR "${FEFW_GEN}/${name}" ${ARGN})
endfunction()

fefw_add_module(main 0 0x7100000000 ${FEFW_SHARDS_MAIN} SITES "${FEFW_SITES}")
fefw_add_module(sdk 1 0x7500000000 ${FEFW_SHARDS_SDK})
fefw_add_module(subsdk0 2 0x7600000000 ${FEFW_SHARDS_SUBSDK0})
fefw_add_module(subsdk1 3 0x7640000000 ${FEFW_SHARDS_SUBSDK1})
fefw_add_module(subsdk2 4 0x7680000000 ${FEFW_SHARDS_SUBSDK2})
fefw_add_module(rtld 5 0x7700000000 1)

set(FEFW_MODULES "")
set(lifted "")
set(all_modules_enabled TRUE)
foreach(m IN LISTS all_modules)
    if(TARGET fefw_${m})
        list(APPEND FEFW_MODULES fefw_${m})
        list(APPEND lifted "${FEFW_GEN}/${m}/funcs.h")
    else()
        set(all_modules_enabled FALSE)
    endif()
endforeach()
add_custom_target(fefw_lift DEPENDS ${lifted})
foreach(t ${FEFW_MODULES})
    add_dependencies(${t} fefw_lift)
endforeach()
add_custom_target(fefw_modules DEPENDS ${FEFW_MODULES})
# FMA3 code generation: the lifted FMADD / FMLA family is std::fma, which without it is a call into the CRT's fmaf (16 % of the game's
# job workers in Dagsion, notes/pacing.md). A fused result is exactly rounded either way; -ffp-contract=off still keeps separate
# multiplies and adds apart. Needs an x64 CPU with FMA3 (2013 on).
foreach(t ${FEFW_MODULES})
    target_compile_options(${t} PRIVATE -mfma)
endforeach()
# Indirect calls look the target up at the call site in the runtime's flat table (nxrecomp/cxx.h, runtime core/dispatch.cpp).
foreach(t ${FEFW_MODULES})
    target_compile_definitions(${t} PRIVATE NX_INLINE_INDIRECT)
endforeach()

# Link check (target fefw_link_check): the six libraries plus stubs for what the runtime provides. Proves every symbol resolves.
if(all_modules_enabled)
    add_executable(fefw_link_check EXCLUDE_FROM_ALL link_check.cpp)
    target_link_libraries(fefw_link_check PRIVATE ${FEFW_MODULES})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_options(fefw_link_check PRIVATE -w -fno-exceptions -fno-rtti)
    else()
        target_compile_options(fefw_link_check PRIVATE /w /EHs-c- /GR-)
    endif()
endif()
