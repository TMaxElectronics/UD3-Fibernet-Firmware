/*
 * Included before every C file (-include, nbproject/configurations.xml).
 *
 * XC32 v2.41's GCC has no __has_include, which TTerm and utilH (Modules/) use to find out whether FreeRTOS, FatFs (ff.h),
 * util.h and TTerm.h are there. In this firmware they all are, so every check is true.
 *
 * It also evaluates an #elif that follows a taken #if, so "#if !defined(__has_warning) ... #elif __has_warning(...)"
 * in the printf.c of Pic32Uart only compiles if the (clang) macro exists.
 */
#ifndef XC32_COMPAT_H
#define XC32_COMPAT_H

#ifndef __has_include
#define __has_include(x) 1
#endif

#ifndef __has_warning
#define __has_warning(x) 0
#endif

#endif
