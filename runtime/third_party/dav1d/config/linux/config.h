/* Based on the vendored config/config.h and the feature checks of upstream VideoLAN dav1d 1.5.1 (BSD-2-Clause, COPYING).
 * This is the x86-64 glibc configuration for -Dbitdepths=8, with ELF assembly when NXRT_DAV1D_ASM is on. */
#pragma once

#ifndef NXRT_DAV1D_ASM
#define NXRT_DAV1D_ASM 0
#endif

#define ARCH_AARCH64 0
#define ARCH_ARM 0
#define ARCH_LOONGARCH 0
#define ARCH_LOONGARCH32 0
#define ARCH_LOONGARCH64 0
#define ARCH_PPC64LE 0
#define ARCH_RISCV 0
#define ARCH_RV32 0
#define ARCH_RV64 0
#define ARCH_X86 1
#define ARCH_X86_32 0
#define ARCH_X86_64 1

#define CONFIG_16BPC 0
#define CONFIG_8BPC 1
#define CONFIG_LOG 1
#define CONFIG_MACOS_KPERF 0
#define ENDIANNESS_BIG 0

#define HAVE_ALIGNED_ALLOC 1
#define HAVE_ASM NXRT_DAV1D_ASM
#define HAVE_AVX512ICL 0
#define HAVE_C11_GENERIC 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_DLSYM 1
#define HAVE_ELF_AUX_INFO 0
#define HAVE_GETAUXVAL 1
#define HAVE_IO_H 0
#define HAVE_MEMALIGN 1
#define HAVE_POSIX_MEMALIGN 1
#define HAVE_PTHREAD_GETAFFINITY_NP 1
#define HAVE_PTHREAD_NP_H 0
#define HAVE_PTHREAD_SETAFFINITY_NP 1
#define HAVE_PTHREAD_SETNAME_NP 1
#define HAVE_PTHREAD_SET_NAME_NP 0
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1

#define PIC 3
#define STACK_ALIGNMENT 16
#define TRIM_DSP_FUNCTIONS 0
