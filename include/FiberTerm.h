/*
 * The Fibernet's own terminal (FiberTerm.c)
 */
#ifndef FIBERTERM_INC
#define FIBERTERM_INC

#include <stdint.h>
#include "FreeRTOS.h"
#include "TTerm.h"

//creates the input stream, the terminal (TERM_handle, declared in TTerm_config.h) and its task
void FIBER_termInit(void);

//input for the terminal (the payload of a MIN debug frame), from any task. What doesn't fit into the stream within
//2 ticks is lost
void FIBER_termFeed(const uint8_t * data, uint16_t length);

//Next key for an interactive command on the serial terminal (TTerm key codes), 0 after the timeout
uint16_t FIBER_termGetKey(TERMINAL_HANDLE * handle, TickType_t timeout);

//prints the banner, returns "" (TERM_startupText in TTerm_config.h)
const char * FIBER_printBanner(void * handle);

#endif
