/*
 * UD3 bootloader: writes a .cyacd image to the UD3 (Boot.c)
 */

#ifndef BOOT_INC
#define BOOT_INC

#include <stdint.h>
#include "TTerm.h"

uint8_t CMD_boot(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

//result of BOOT_flashUD3()
typedef enum{
    BOOT_RESULT_DONE = 0,       //the flash ran, its result is in /UD3_flash.log
    BOOT_RESULT_NO_FILE,        //the image couldn't be opened
    BOOT_RESULT_NO_LOG,         //the log couldn't be created
    BOOT_RESULT_NO_MEMORY,
    BOOT_RESULT_BUSY,           //another flash is running (terminal and FTP can both start one)
} BOOT_RESULT;

BOOT_RESULT BOOT_flashUD3(const char * path, uint16_t * flashResult);

//1 while a flash uses the serial link
unsigned BOOT_isFlashRunning(void);

//Asks whether the UD3's Cypress bootloader is listening on the serial link: 1 it answered, 0 no answer within
//UD3_PROBE_WAIT_MS, -1 not asked because a flash is running. Takes the serial link for that time (raw mode).
//Only meant for a UD3 that is silent, see BOOT_probe in Boot.c for what it sends
int BOOT_probeBootloader(void);

#endif
