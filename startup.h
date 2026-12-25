#ifndef STARTUP_INC
#define STARTUP_INC

#include <stdint.h>
#include "TTerm.h"
#include "ff.h"


void startServices();
uint8_t CMD_getBLState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t CMD_verify(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
unsigned BL_verifyFile(FIL * file, TERMINAL_HANDLE * handle);

#endif
