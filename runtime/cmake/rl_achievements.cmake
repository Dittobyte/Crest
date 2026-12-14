# SPDX-License-Identifier: GPL-3.0-or-later
# Recomp Achievements by elripalda (third_party/rl_achievements/VERSION).
# Build the SDK sources here: upstream's install rules expect the rest of its checkout.
# No RL_ACH_WITH_RA: Crest only uses the RecompLauncher events API.
set(_rl "${CMAKE_CURRENT_SOURCE_DIR}/third_party/rl_achievements")
set(_rc "${_rl}/third_party/rcheevos")
file(GLOB _rc_sources CONFIGURE_DEPENDS "${_rc}/src/runtime/*.c" "${_rc}/src/util/*.c")
add_library(rl_achievements STATIC
    "${_rl}/src/rl_achievements.c" "${_rl}/src/rl_ra.c" "${_rl}/src/rl_ra_http.c"
    "${_rl}/third_party/cjson/cJSON.c" ${_rc_sources})
target_include_directories(rl_achievements PUBLIC "${_rl}/include"
    PRIVATE "${_rc}/include" "${_rc}/src" "${_rl}/third_party/cjson")
target_compile_definitions(rl_achievements PRIVATE RC_DISABLE_LUA)
set_target_properties(rl_achievements PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
if(WIN32)
    target_compile_options(rl_achievements PRIVATE /w)
    target_link_libraries(nxrt PRIVATE bcrypt winhttp)
else()
    target_compile_options(rl_achievements PRIVATE -w)
    find_package(Threads REQUIRED)
    target_link_libraries(rl_achievements PUBLIC Threads::Threads m)
endif()
target_include_directories(nxrt SYSTEM PRIVATE "${_rl}/third_party/cjson")
target_link_libraries(nxrt PRIVATE rl_achievements)
