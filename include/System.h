#ifndef SYSTEM_H
#define SYSTEM_H

#include <xc.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
//register types of the Pic32 libraries (Modules/), which expect them to come with System.h
#include "Pic32Types.h"

extern const char * SYS_BOOTCODES[];
extern const char SYS_fullBar[];
extern const char SYS_emptyBar[];

enum BOOTLOADER_CODE{
    BOOTLOADER_EXIT_NOSD,
    BOOTLOADER_EXIT_SD_INIT_FAIL,
    BOOTLOADER_EXIT_NO_BOOTFILE,
    BOOTLOADER_EXIT_INVALID_BOOTFILE,
    BOOTLOADER_EXIT_UPDATE_COMPLETE
};

//a non scheduler dependent wait function. Used in exception handlers where no interrupts are enabled
void SYS_waitCP0(uint16_t length);

uint32_t SYS_getCPULoadFine(TaskStatus_t * taskStats, uint32_t taskCount, uint32_t sysTime);
const char * SYS_getTaskStateString(eTaskState state);

//Pointer to the same memory that is safe to hand to the DMA (Pic32DMA). The PIC32MX has no cache, so every
//pointer already is.
uint32_t * SYS_makeCoherent(uint32_t * nonCoherent);
uint32_t * SYS_makeNonCoherent(uint32_t * coherent);

#endif
