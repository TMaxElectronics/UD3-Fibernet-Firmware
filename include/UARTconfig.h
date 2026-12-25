/*
 * Configuration of the Pic32Uart library (Modules/Pic32Uart). The module table (Uart_moduleMap) and the interrupt
 * vectors are in the library's UartConfig.c, which is written for the PIC32MX1xx/2xx.
 */
#ifndef UART_CONFIG_H
#define UART_CONFIG_H

#include "FreeRTOSConfig.h"

#define UART_NUM_MODULES 2

#define UART_MALLOC(X) pvPortMalloc(X)
#define UART_FREE(X) vPortFree(X)

//clock of the baud rate generator
#define UART_CLK_Hz configPERIPHERAL_CLOCK_HZ

//size of the receive ring buffer the DMA fills (the library uses the same size for its printf buffer, which
//SerialLink.c gives back, see there)
#define UART_BUFFERSIZE 2048

//the library's event stream (one byte per error interrupt). Nothing reads it here, so it only has to exist
#define UART_EVENTBUFFER_SIZE 4

extern const UartDescriptor_t Uart_moduleMap[UART_NUM_MODULES];

//Used by library functions the Fibernet doesn't call (UART_updateBaudForSleep, UART_printf), which still have
//to compile and link: there is no secondary clock, and this FreeRTOS has no xTaskIsInCriticalSection()
#define configSECONDARY_CLOCK_HZ configPERIPHERAL_CLOCK_HZ
#define xTaskIsInCriticalSection() 0

#endif
