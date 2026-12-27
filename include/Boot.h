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

//The steps of a flash that take time, for whoever shows its progress (the FTP command FLASH, docs/ftp-flash-progress.md)
typedef enum{
    BOOT_PHASE_ENTER = 0,       //the UD3 is restarted into its bootloader and asked for its type (done and total are 0)
    BOOT_PHASE_WRITE,           //rows are written and checked one by one: done of total bytes of the image file are through
} BOOT_PHASE;
//Called from the task that runs the flash: once when a phase begins, during BOOT_PHASE_WRITE at most every
//BOOT_PROGRESS_INTERVAL_MS, and with done == total after the last row of a flash without errors
typedef void (*BOOT_ProgressCallback)(BOOT_PHASE phase, uint32_t done, uint32_t total, void * context);
#define BOOT_PROGRESS_INTERVAL_MS 500
//as BOOT_flashUD3, with progress reports (progress may be NULL)
BOOT_RESULT BOOT_flashUD3WithProgress(const char * path, uint16_t * flashResult, BOOT_ProgressCallback progress, void * context);

//1 while a flash uses the serial link
unsigned BOOT_isFlashRunning(void);

//Asks whether the UD3's Cypress bootloader is listening on the serial link: 1 it answered, 0 no answer within
//UD3_PROBE_WAIT_MS, -1 not asked because a flash is running. Takes the serial link for that time (raw mode).
//Only meant for a UD3 that is silent, see BOOT_probe in Boot.c for what it sends
int BOOT_probeBootloader(void);

#endif
