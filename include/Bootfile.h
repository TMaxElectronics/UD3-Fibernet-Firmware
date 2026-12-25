/*
 * The Fibernet's own firmware update through the SD bootloader (Bootfile.c)
 */
#ifndef BOOTFILE_INC
#define BOOTFILE_INC

#include <stdint.h>
#include "TTerm.h"
#include "ff.h"

//exit codes of the SD bootloader (PIC32_SD_BL.X/newmain.c has the same list)
enum BOOTLOADER_CODE{
    BOOTLOADER_EXIT_NOSD,
    BOOTLOADER_EXIT_SD_INIT_FAIL,
    BOOTLOADER_EXIT_NO_BOOTFILE,
    BOOTLOADER_EXIT_INVALID_BOOTFILE,
    BOOTLOADER_EXIT_UPDATE_COMPLETE
};

//Takes the bootloader's exit code out of TMR2. Has to run before anything starts timer 2
void BL_captureExitCode(void);

//renames /boot.hex to /bootDone.hex, if there is one (called when the SD card has been mounted)
void BL_markBootfileDone(void);

//1 if every line of the (open) Intel HEX file can be parsed; shows the progress on the terminal
unsigned BL_verifyFile(FIL * file, TERMINAL_HANDLE * handle);

uint8_t CMD_getBLState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t CMD_verify(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

#endif
