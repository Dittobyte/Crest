# SPDX-License-Identifier: GPL-3.0-or-later
# The native x86-64 Linux build (option NXRT_LINUX_NATIVE, docs/LINUX_NATIVE_PLAN.md). Included by CMakeLists.txt on Linux only; the
# Windows configure never reads this file.
# The platform branch, the POSIX defines, the shim's include path and TLS model follow Recompia's runtime/CMakeLists.txt (Dittobyte/Recompia
# at cc422cb3, GPL-3.0-or-later; its Linux port by mishap, a2f42a19).

# The POSIX shim (src/os/nx_os.h) stands in for the Win32 API. -Wno-deprecated-declarations covers the shim's deliberate use of
# pthread_* primitives. glibc hides POSIX and BSD declarations behind feature-test macros, and -std=c++20 with extensions off defines
# __STRICT_ANSI__, which turns them off: _GNU_SOURCE turns them on for the whole tree.
add_compile_options(-Wno-unused-parameter -Wno-missing-field-initializers -Wno-deprecated-declarations)
add_compile_definitions(NXRT_POSIX=1 NXRT_LINUX_NATIVE=1 _GNU_SOURCE=1)
# lld: the Windows sources name their import libraries with #pragma comment(lib, ...), which clang turns into ELF .deplibs entries that
# only lld reads; --no-dependent-libraries (below) makes it ignore them.
set(CMAKE_LINKER_TYPE LLD)

# Sources the Linux build leaves out (runtime/... paths relative to this folder). The list only shrinks: each entry names the step of
# docs/LINUX_NATIVE_PLAN.md section 6 that takes it off, or why it stays off.
set(NXRT_LINUX_EXCLUDES
    # Windows-only by design
    "src/os/sync.cpp"                       # unused guest-address sync table (plan 2.3); Windows keeps it
    "tests/test_sync.cpp"                   # its test group
    "src/core/entry_patch.cpp"              # Windows-only PE mod swap (Obelisk #422)
    "src/core/mod_swap.cpp"                 # Windows-only PE mod swap (Obelisk #422)
    "tests/test_mod_swap.cpp"               # its test group
    "src/media/movie_mf.cpp"                # Media Foundation; the AV1 path (movie_vdec) plays the movies
    "tests/test_movie_mf.cpp"
    "src/services/audio_xaudio2.cpp"        # XAudio2 sink; Linux: the SDL3 sink (L7)
    "tests/test_svc_xaudio2.cpp"             # tests the Windows XAudio2 implementation directly
    "src/services/audio_devices.cpp"        # WASAPI device list; Linux: SDL3 (L7)
    "src/services/audio_spatial.cpp"        # Windows spatial audio (ISpatialAudioClient); [audio] spatial is Windows-only
    "src/gfx/extras/win_display.cpp"         # DXGI display query; Linux: SDL3 window HDR properties
    # until a step brings it back
    "src/mem/unmapped.cpp"                  # needs an x86-64 CONTEXT with write-back and single step (L3: stays out, unmapped_access = crash)
    "src/gfx/extras/temporal_dlss.cpp"       # vendor DLLs; Linux: not available (L11)
    "src/gfx/extras/temporal_xess.cpp"       # vendor DLLs; Linux: not available (L11)
    "src/gfx/extras/temporal_ffx.cpp"        # vendor DLLs; Linux: not available (L11)
    "src/gfx/extras/ffx_files.cpp"           # vendor DLLs; Linux: not available (L11)
    "src/gfx/extras/framegen.cpp"            # vendor DLLs; Linux: not available (L11)
    "src/gfx/extras/framegen_ffx.cpp"        # vendor DLLs; Linux: not available (L11)
    "src/gfx/nvn/nvn_framegen.cpp"           # vendor DLLs; Linux: not available (L11)
)

# Removes the excluded sources from the list variable `var`.
function(nxrt_linux_filter var)
    set(out "")
    foreach(f ${${var}})
        file(RELATIVE_PATH rel "${PROJECT_SOURCE_DIR}" "${f}")
        if(NOT rel IN_LIST NXRT_LINUX_EXCLUDES)
            list(APPEND out "${f}")
        endif()
    endforeach()
    set(${var} "${out}" PARENT_SCOPE)
endfunction()

# After Recompia (Dittobyte/Recompia, runtime/third_party/miniz/CMakeLists.txt at cc422cb3).
# The album uses the PNG encoder only.
add_library(nxrt_miniz STATIC "${PROJECT_SOURCE_DIR}/third_party/miniz/miniz.c")
target_include_directories(nxrt_miniz PUBLIC "${PROJECT_SOURCE_DIR}/third_party/miniz")
target_compile_definitions(nxrt_miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_ZLIB_APIS MINIZ_NO_INFLATE_APIS)
set_target_properties(nxrt_miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The runtime library's Linux settings.
function(nxrt_linux_target tgt)
    # Called after NXRT_BUILD_GFX is declared. The graphics shell supplies these symbols when built (L4).
    if(NOT NXRT_BUILD_GFX)
        # The display settings and render status are plain state with no GPU behind them: the core build takes the real files, so the
        # mod API's graphics and render interfaces (services/mod_nxp_graphics.cpp, mod_nxp_render.cpp) and their tests work in it too.
        target_sources(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/linux_no_gfx.cpp" "${PROJECT_SOURCE_DIR}/src/gfx/extras/extras_state.cpp"
                                      "${PROJECT_SOURCE_DIR}/src/gfx/extras/hdr_math.cpp" "${PROJECT_SOURCE_DIR}/src/gfx/render_status.cpp")
        target_include_directories(${tgt} PRIVATE "${PROJECT_SOURCE_DIR}/src/gfx")
    endif()
    # `<windows.h>` and the other Win32 SDK headers resolve to src/os/compat/, which forward to the shim. Only on this target, so the
    # Windows build keeps the real SDK headers.
    target_include_directories(${tgt} PUBLIC "${PROJECT_SOURCE_DIR}/src/os" "${PROJECT_SOURCE_DIR}/src/os/compat")
    # The signal handler's thread-locals must be a plain thread-pointer access: the default global-dynamic model calls __tls_get_addr,
    # which is not async-signal-safe. initial-exec is allowed in a shared object and resolves before main.
    file(GLOB _shim_tls "${PROJECT_SOURCE_DIR}/src/os/os_posix.cpp" "${PROJECT_SOURCE_DIR}/src/os/os_posix_thread.cpp"
                        "${PROJECT_SOURCE_DIR}/src/os/os_posix_seh.cpp")
    set_source_files_properties(${_shim_tls} PROPERTIES COMPILE_OPTIONS "-ftls-model=initial-exec")
    # dlopen/dlsym and pthreads: in libc on a current glibc; naming them keeps older ones working.
    target_link_libraries(${tgt} PUBLIC ${CMAKE_DL_LIBS} pthread)
    target_link_libraries(${tgt} PRIVATE nxrt_miniz)
    target_link_options(${tgt} PUBLIC "-Wl,--no-dependent-libraries")
endfunction()

# Test groups that still fail on native Linux, each with the step that fixes it. CTest gives them the label linux_pending; the
# Linux CI job runs `ctest -LE linux_pending`. The list only shrinks: a step removes its groups when they pass.
set(NXRT_LINUX_PENDING_TESTS)
cmake_language(DEFER DIRECTORY "${PROJECT_SOURCE_DIR}" CALL nxrt_linux_label_pending)
function(nxrt_linux_label_pending)
    # The language tests (svc_am, svc_settings, svc_common) expect an en-US host, as the Windows runners are; the host locale decides
    # the console language (os_posix_process.cpp GetUserDefaultUILanguage), so every test group runs with a fixed C locale.
    get_property(_all DIRECTORY "${PROJECT_SOURCE_DIR}" PROPERTY TESTS)
    foreach(t ${_all})
        set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT "LC_ALL=C.UTF-8")
    endforeach()
    set(_pending ${NXRT_LINUX_PENDING_TESTS})
    if(NOT NXRT_TEST_GAME)
        list(APPEND _pending svc_common)   # needs a registered game module (title language mask); the core-only configure has none
    endif()
    foreach(t ${_pending})
        if(TEST ${t})
            set_tests_properties(${t} PROPERTIES LABELS linux_pending)
        endif()
    endforeach()
endfunction()
