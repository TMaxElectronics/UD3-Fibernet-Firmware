#include <xc.h>
#include <stdint.h>

#include "TTerm_AC.h"

#ifndef TTERM_CMD
#define TTERM_CMD

AC_LIST_HEAD * head;

uint8_t CMD_testCommandHandler(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t TERM_testCommandAutoCompleter(TERMINAL_HANDLE * handle, void * params);
uint8_t CMD_help(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t CMD_cls(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

uint8_t CMD_boot(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

//result of BOOT_flashUD3()
typedef enum{
    BOOT_RESULT_DONE = 0,       //the flash ran, its result is in /UD3_flash.log
    BOOT_RESULT_NO_FILE,        //the image couldn't be opened
    BOOT_RESULT_NO_LOG,         //the log couldn't be created
    BOOT_RESULT_NO_MEMORY,
} BOOT_RESULT;

BOOT_RESULT BOOT_flashUD3(const char * path, uint16_t * flashResult);

uint8_t CMD_reset(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);

#endif