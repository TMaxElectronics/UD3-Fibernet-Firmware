#ifndef FS_INC
#define FS_INC

#include <xc.h>
#include <stdint.h>
#include "ff.h"

/*
 * Error counters of the SD card driver (Modules/Pic32FastSd/mmcpic32.c), read with
 * disk_ioctl(0, SD_DIAG_IOCTL, &diag). The driver includes this file and only has the counters if they are defined
 * here; a driver without them answers the request with an error.
 */
#define SD_DIAG_IOCTL 200
typedef struct{
    uint32_t readErrors, writeErrors;       //reads / writes that failed (the second try counts as well)
    uint32_t recoveries;                    //the card was initialised again after an error and took commands again
    uint32_t recoveriesFailed;              //it didn't: the driver gave the card up
    uint32_t inits;                         //times the card was initialised from "not initialised"
    uint32_t spiOverflows;                  //the SPI receiver was found blocked by an overflow
    //the last error
    uint32_t lastWasWrite;
    uint32_t lastStage;                     //SD_STAGE_...: 1 card stayed busy, 2 command not accepted, 3 no data, 4 data not accepted
    uint32_t lastCommand;                   //command number
    uint32_t lastValue;                     //what the card answered at that point
    uint32_t lastSector;
    //now
    uint32_t cardType;
    uint32_t notInitialised;
} SdDiag_t;

//what the FS task knows about the card
typedef struct{
    unsigned present;           //a card is in the slot
    unsigned ready;             //and it is initialised and mounted
    unsigned lost;              //the driver gave it up after an error, the task is trying to initialise it again
    uint32_t lostCount;         //how often that happened
    uint32_t mounts;            //how often a card was mounted
} FsState_t;
void FS_getState(FsState_t * state);

//a short text for the result of a file operation, for messages to the user ("SD card does not respond", "file not found")
const char * FS_errorText(FRESULT result);
//f_open that also says why it failed. Returns NULL then; result may be NULL
FIL * FS_open(const char * path, BYTE mode, FRESULT * result);

void FS_task(void * params);
uint8_t FS_dirUp(char * path);
char * FS_newCWD(char * oldPath, char * newPath);
//for RtosFs and the SD card driver (Pic32FastSd): 1 if the card is there and initialised
uint32_t FS_clearPowerTimeout();

#endif
