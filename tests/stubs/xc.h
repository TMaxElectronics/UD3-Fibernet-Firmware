/*
 * PIC32 registers for the host tests: plain variables (stub_hw.c), as far as the compiled firmware files name them.
 */
#ifndef STUB_XC_H
#define STUB_XC_H

#include <stdint.h>
#include <stddef.h>

#define STUB_REGISTERS(R)                                                                                               \
    R(TRISA) R(TRISB) R(ANSELA) R(ANSELB) R(LATBSET) R(LATBCLR) R(LATASET) R(TRISACLR) R(TRISBCLR) R(CNPUASET) R(ODCASET)          \
    R(ODCBSET) R(DMACON) R(DCRCCON) R(T2CON) R(T3CON) R(TMR2) R(TMR3) R(RPA3R) R(RPA4R)
#define STUB_DECLARE_REGISTER(NAME) extern volatile uint32_t NAME;
STUB_REGISTERS(STUB_DECLARE_REGISTER)

extern volatile struct{ unsigned RA0 : 1; } PORTAbits;

#define _SPI1STAT_SPIROV_MASK 0x0040
#define _DCH0INT_CHERIF_MASK 0x0001
#define _LATA_LATA2_MASK    0x0004
#define _LATB_LATB2_MASK    0x0004
#define _LATB_LATB3_MASK    0x0008
#define _LATB_LATB4_MASK    0x0010
#define _LATB_LATB9_MASK    0x0200
#define _TRISA_TRISA2_MASK  0x0004
#define _TRISA_TRISA3_MASK  0x0008
#define _TRISA_TRISA4_MASK  0x0010
#define _TRISB_TRISB2_MASK  0x0004
#define _TRISB_TRISB3_MASK  0x0008
#define _TRISB_TRISB4_MASK  0x0010
#define _TRISB_TRISB7_MASK  0x0080
#define _TRISB_TRISB8_MASK  0x0100
#define _TRISB_TRISB9_MASK  0x0200
#define _TRISB_TRISB14_MASK 0x4000
#define _TRISB_TRISB15_MASK 0x8000
#define _CNPUA_CNPUA0_MASK  0x0001
#define _ODCA_ODCA2_MASK    0x0004
#define _ODCB_ODCB2_MASK    0x0004
#define _ODCB_ODCB3_MASK    0x0008
#define _DMACON_ON_MASK     0x8000

//the user's driver libraries (Modules/Pic32DMA, Pic32Spi, Pic32Timer) choose their code by the registers that exist.
//Only their headers are compiled here: the four DMA channels of the PIC32MX270F256B
#define DCH0CON DCH0CON
#define DCH1CON DCH1CON
#define DCH2CON DCH2CON
#define DCH3CON DCH3CON

uint32_t _CP0_GET_COUNT(void);

//memory map of the PIC32MX270F256B, from XC32 v2.41 (proc/p32mx270f256b.h)
#define __EXCEPTION_MEM_BASE            0x9D03F000
#define __EXCEPTION_MEM_LENGTH          0x1000
#define __KSEG0_PROGRAM_MEM_BASE        0x9D000000
#define __KSEG0_PROGRAM_MEM_LENGTH      0x3F000
#define __KSEG1_BOOT_MEM_BASE           0xBFC00000
#define __KSEG1_BOOT_MEM_LENGTH         0x490
#define __CONFIGSFRS_BASE               0xBFC00BF0
#define __CONFIGSFRS_LENGTH             0x10

#endif
