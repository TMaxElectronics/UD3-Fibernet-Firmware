/*
 * Register helper types the Pic32Uart and Pic32Timer libraries expect in "Pic32Types.h". None of the library
 * repositories contains this header, so it is written here from the way the libraries use the types.
 */
#ifndef PIC32_TYPES_H
#define PIC32_TYPES_H

#include <stdint.h>

//a PIC32 register with its CLR/SET/INV shadow registers (IECx, IFSx, IPCx ...)
typedef struct{
    volatile uint32_t w;
    volatile uint32_t CLR;
    volatile uint32_t SET;
    volatile uint32_t INV;
} Pic32SetClearMap_t;

//the five interrupt priority bits of one interrupt source in an IPCx register
typedef union{
    struct{
        uint32_t subPriority:2;
        uint32_t priority:3;
    };
    uint32_t map;
} Pic32PrioBits_t;

#endif
