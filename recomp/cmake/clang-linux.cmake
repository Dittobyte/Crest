# SPDX-License-Identifier: GPL-3.0-or-later
# Native x86-64 Linux toolchain (configure with -G Ninja). Leave the system and ABI at the host defaults.
set(CMAKE_C_COMPILER /usr/bin/clang)
set(CMAKE_CXX_COMPILER /usr/bin/clang++)
set(CMAKE_LINKER /usr/bin/ld.lld)
# Clang drives the links, so tell it which linker to invoke. CMAKE_LINKER alone does not do that.
set(CMAKE_EXE_LINKER_FLAGS_INIT "--ld-path=${CMAKE_LINKER}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "--ld-path=${CMAKE_LINKER}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "--ld-path=${CMAKE_LINKER}")

if(NOT DEFINED ENV{NX_NO_SCCACHE})
  find_program(NX_SCCACHE sccache)
  if(NX_SCCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${NX_SCCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${NX_SCCACHE}")
  endif()
endif()
