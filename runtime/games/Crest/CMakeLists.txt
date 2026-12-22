# SPDX-License-Identifier: GPL-3.0-or-later
# The Fire Emblem: Fortune's Weave game module (docs/GAME_BOUNDARY.md, Crest_game.h). Libraries, each a superset of the one before:
#   nxrt_game_Crest_data   identity, file names (pure data; the launcher links it)
#   nxrt_game_Crest_core   + title facts (links nxrt)
#   nxrt_game_Crest        + play-mode hooks (links nxrt_gfx; only with NXRT_BUILD_GFX). Crest.exe links this one.
set(_crest "${CMAKE_CURRENT_SOURCE_DIR}")
set(_rt "${PROJECT_SOURCE_DIR}")

add_library(nxrt_game_Crest_data STATIC "${_crest}/Crest_data.cpp")
target_include_directories(nxrt_game_Crest_data PUBLIC "${_rt}/include" "${_rt}/games" "${_crest}")
target_compile_features(nxrt_game_Crest_data PUBLIC cxx_std_20)

add_library(nxrt_game_Crest_core STATIC "${_crest}/Crest_core.cpp")
target_link_libraries(nxrt_game_Crest_core PUBLIC nxrt_game_Crest_data nxrt)

if(TARGET nxrt_gfx)
    add_library(nxrt_game_Crest STATIC "${_crest}/Crest_game.cpp" "${_crest}/Crest_play.cpp" "${_crest}/Crest_frame.cpp" "${_crest}/Crest_realstep.cpp" "${_crest}/Crest_detail.cpp" "${_crest}/Crest_res.cpp" "${_crest}/Crest_twprobe.cpp" "${_crest}/Crest_atkprobe.cpp" "${_crest}/Crest_prompts.cpp"
                "${_crest}/Crest_menu.cpp" "${_crest}/Crest_wide.cpp" "${_crest}/Crest_mouse.cpp" "${_crest}/Crest_sysmenu.cpp" "${_crest}/Crest_optmenu.cpp" "${_crest}/Crest_saveslot.cpp" "${_crest}/Crest_modmenu.cpp" "${_crest}/Crest_msg.cpp" "${_crest}/Crest_crowd.cpp" "${_crest}/Crest_camera.cpp" "${_crest}/Crest_shake.cpp" "${_crest}/Crest_filecache.cpp" "${_crest}/Crest_build.cpp"
                "${_crest}/Crest_achieve.cpp")
    target_include_directories(nxrt_game_Crest PUBLIC "${_rt}/src/gfx" "${_rt}/src/gfx/play")
    target_link_libraries(nxrt_game_Crest PUBLIC nxrt_game_Crest_core nxrt_gfx recomp_achievements)
endif()

# Recomp Achievements (Ripalda, github.com/elripalda/RecompAchievements; third_party/recomp_achievements/README.md): the events side only
# (rl_achievements.c, cJSON, rcheevos' runtime and util), as its sdk/CMakeLists.txt builds it without the RetroAchievements part.
if(TARGET nxrt_gfx)
    set(_ra "${_rt}/third_party/recomp_achievements")
    file(GLOB _ra_rc "${_ra}/third_party/rcheevos/src/runtime/*.c" "${_ra}/third_party/rcheevos/src/util/*.c")
    add_library(recomp_achievements STATIC "${_ra}/src/rl_achievements.c" "${_ra}/src/rl_ra_stub.c" "${_ra}/third_party/cjson/cJSON.c" ${_ra_rc})
    target_include_directories(recomp_achievements PUBLIC "${_ra}/include"
        PRIVATE "${_ra}/third_party/rcheevos/include" "${_ra}/third_party/rcheevos/src" "${_ra}/third_party/cjson")
    target_compile_definitions(recomp_achievements PRIVATE RC_DISABLE_LUA _CRT_SECURE_NO_WARNINGS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        target_compile_options(recomp_achievements PRIVATE -Wno-macro-redefined)   # rl_achievements.c defines WIN32_LEAN_AND_MEAN again
    endif()
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(recomp_achievements PUBLIC Threads::Threads m)
    endif()
endif()
