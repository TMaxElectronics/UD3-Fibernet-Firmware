/*
 * Configuration of the Pic32DMA library (Modules/Pic32DMA) for the PIC32MX270F256B: where the interrupt enable,
 * flag and priority bits of the four DMA channels are.
 */
#ifndef DMA_CONFIG_H
#define DMA_CONFIG_H

#include <xc.h>

//Pic32Spi (at its current head) still uses the old name of the channel handle type
#define DMA_HANDLE_t DmaHandle_t

#define DMA_IEC             IEC1
#define DMA_IFSCLR          IFS1CLR
#define DMA_IEC_BASEMASK    _IEC1_DMA0IE_MASK

#define DMA_IPC_CH0         IPC10bits.DMA0IP
#define DMA_ISPC_CH0        IPC10bits.DMA0IS
#define DMA_IPC_CH1         IPC10bits.DMA1IP
#define DMA_ISPC_CH1        IPC10bits.DMA1IS
#define DMA_IPC_CH2         IPC10bits.DMA2IP
#define DMA_ISPC_CH2        IPC10bits.DMA2IS
#define DMA_IPC_CH3         IPC10bits.DMA3IP
#define DMA_ISPC_CH3        IPC10bits.DMA3IS

#endif
