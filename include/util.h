/*
 * Wrapper for Modules/utilH/include/util.h.
 *
 * XC32 2.41's <sys/endian.h> (pulled in by <stdio.h>) defines LITTLE_ENDIAN
 * and BIG_ENDIAN as macros, which breaks utilH's
 * "typedef enum {LITTLE_ENDIAN, BIG_ENDIAN} Endiannes_t". The macros are
 * hidden while the library header is read and restored afterwards, so the
 * system headers keep seeing their values. ./include comes before
 * ./Modules/utilH/include in the include path, so every "util.h" lands here.
 */
#ifndef FIBERNET_UTIL_WRAPPER_H
#define FIBERNET_UTIL_WRAPPER_H

#pragma push_macro("LITTLE_ENDIAN")
#pragma push_macro("BIG_ENDIAN")
#undef LITTLE_ENDIAN
#undef BIG_ENDIAN
#include "../Modules/utilH/include/util.h"
#pragma pop_macro("BIG_ENDIAN")
#pragma pop_macro("LITTLE_ENDIAN")

#endif
