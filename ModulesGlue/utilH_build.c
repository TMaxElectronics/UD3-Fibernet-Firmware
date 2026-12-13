/*
 * Builds Modules/utilH/util.c. util.c compares against the Endiannes_t
 * constants LITTLE_ENDIAN/BIG_ENDIAN, which XC32 2.41 also defines as macros
 * (1234/4321) in <sys/endian.h>. All headers util.c uses are included first,
 * then the macros are removed so util.c sees the enum constants. (System.h has no
 * include guard, so util.c includes it itself; its own headers are included here.)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "ff.h"
#include "TTerm.h"
#include <xc.h>
#include "FreeRTOS.h"
#include "task.h"
#include "util.h"

#undef LITTLE_ENDIAN
#undef BIG_ENDIAN

#include "../Modules/utilH/util.c"

#if defined(LITTLE_ENDIAN) || defined(BIG_ENDIAN)
#error "a header redefined LITTLE_ENDIAN/BIG_ENDIAN inside util.c: its Endiannes_t comparisons would be wrong"
#endif
