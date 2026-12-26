#include <xc.h>
#include <stdint.h>
#include <string.h>

#include "FreeRTOSConfig.h"
#include "System.h"
#include "task.h"
#include "SPI.h"
#include "Timer.h"

const char SYS_fullBar[] = "=======================================================";
const char SYS_emptyBar[] = "-------------------------------------------------------";

//a non scheduler dependent wait function. Used in exception handlers where no interrupts are enabled
void SYS_waitCP0(uint16_t length){
    uint32_t startCount = _CP0_GET_COUNT();
    uint32_t ticks = length * (configCPU_CLOCK_HZ / 2000);
    //compare the elapsed time, so the core timer overflowing during the wait doesn't matter
    while((_CP0_GET_COUNT() - startCount) < ticks);
}


uint32_t * SYS_makeCoherent(uint32_t * nonCoherent){
    return nonCoherent;
}

uint32_t * SYS_makeNonCoherent(uint32_t * coherent){
    return coherent;
}

struct __SPIHandle_t__ * SYS_initSpi(uint32_t module, volatile uint32_t* SDOPin, uint8_t SDIPin, uint8_t spiMode, uint32_t clkFreq){
    SPIHandle_t * handle = SPI_init(module, SDOPin, SDIPin, spiMode, clkFreq);
    if(handle == NULL) return NULL;
    
    //the library doesn't initialise these fields of its handle (its memory is not zeroed). SPI_setDMAEnabled and
    //SPI_sendBytes read them
    handle->dmaEnabled = 0;
    handle->rxDMA = NULL;
    handle->txDMA = NULL;
    handle->currentDevice = NULL;
    
    //The library samples the input in the middle of the data output time (SMP = 0) in modes 0 to 3. The Fibernet's
    //own driver always sampled at the end (SMP = 1), so that is the setting the SD card and the LAN9250 have always
    //been running with (24 MHz clock). Keep it.
    handle->CON->ON = 0;
    handle->CON->SMP = 1;
    handle->CON->ON = 1;
    
    return handle;
}

//timer 2 with timer 3 as its upper half, and the index of the 1:256 prescaler of a type B timer
#define SYS_RUNTIME_TIMER 2
#define SYS_RUNTIME_TIMER_PRESCALER_256 7

void SYS_startRunTimeCounter(void){
    //The library's handle type has the same name as the one in FreeRTOS' timers.h (TimerHandle_t), a fixed library
    //calls it TmrHandle_t. Taking the type from Tmr_init builds with both
    __typeof__(Tmr_init(0, 0)) timer = Tmr_init(SYS_RUNTIME_TIMER, 1);
    configASSERT(timer != NULL);
    
    //the period registers keep their value (0xffffffff after a reset), the counter just runs through
    TMR_setPrescaler(timer, SYS_RUNTIME_TIMER_PRESCALER_256);
    TMR_setEnabled(timer, 1);
}

uint32_t SYS_runTimeToLoad(uint32_t runTime, uint32_t sysTime){
    //Right after the run time counter has wrapped around (every 6.4 h) the total is below one tick's worth, and the
    //divisor would be 0: a division by zero is a trap on this CPU. No load can be told then
    uint32_t divisor = sysTime / configTICK_RATE_HZ;
    if(divisor == 0) return 0;
    return runTime / divisor;
}

uint32_t SYS_getCPULoadFine(TaskStatus_t * taskStats, uint32_t taskCount, uint32_t sysTime){
    uint32_t currTask = 0;
    volatile TaskStatus_t * ct = &taskStats[0];
    for(;currTask < taskCount; currTask++){
        ct = &taskStats[currTask];
        configASSERT(ct > 0xa0000000 && ct < 0xa0010000);
        if(strncmp(taskStats[currTask].pcTaskName, "IDLE", configMAX_TASK_NAME_LEN) == 0){
            if(sysTime < configTICK_RATE_HZ) return 0;      //too early to tell, see SYS_runTimeToLoad
            uint32_t idle = SYS_runTimeToLoad(taskStats[currTask].ulRunTimeCounter, sysTime);
            return (idle > configTICK_RATE_HZ) ? 0 : configTICK_RATE_HZ - idle;
        }
    }
    return -1;
}

const char * SYS_getTaskStateString(eTaskState state){
    switch(state){
        case eRunning:
            return "running";
        case eReady:
            return "ready";
        case eBlocked:
            return "blocked";
        case eSuspended:
            return "suspended";
        case eDeleted:
            return "deleted";
        default:
            return "invalid";
    }
}