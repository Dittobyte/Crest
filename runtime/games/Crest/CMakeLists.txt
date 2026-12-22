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
                "${_crest}/Crest_menu.cpp" "${_crest}/Crest_wide.cpp" "${_crest}/Crest_mouse.cpp" "${_crest}/Crest_sysmenu.cpp" "${_crest}/Crest_optmenu.cpp" "${_crest}/Crest_saveslot.cpp" "${_crest}/Crest_modmenu.cpp" "${_crest}/Crest_msg.cpp" "${_crest}/Crest_crowd.cpp" "${_crest}/Crest_camera.cpp" "${_crest}/Crest_filecache.cpp" "${_crest}/Crest_build.cpp")
    target_include_directories(nxrt_game_Crest PUBLIC "${_rt}/src/gfx" "${_rt}/src/gfx/play")
    target_link_libraries(nxrt_game_Crest PUBLIC nxrt_game_Crest_core nxrt_gfx)
endif()
