; VideoLAN dav1d 1.5.1 (BSD-2-Clause, COPYING), meson.build: NASM config for x86-64 Linux ELF.
; ELF symbols have no leading underscore, so PREFIX is left undefined.
%define ARCH_X86_32 0
%define ARCH_X86_64 1
%define FORCE_VEX_ENCODING 0
%define PIC 1
%define STACK_ALIGNMENT 16
%define private_prefix dav1d
