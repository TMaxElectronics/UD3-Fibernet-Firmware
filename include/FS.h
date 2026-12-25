#ifndef FS_INC
#define FS_INC

#include <xc.h>
#include <stdint.h>

void FS_task(void * params);
unsigned FS_isCardPresent();
uint8_t FS_dirUp(char * path);
char * FS_newCWD(char * oldPath, char * newPath);
//for RtosFs and the SD card driver (Pic32FastSd): 1 if the card is there and initialised
uint32_t FS_clearPowerTimeout();

#endif
