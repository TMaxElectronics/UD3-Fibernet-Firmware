/*
 * TTerm configuration of the Fibernet (TTerm is the submodule Modules/TTerm)
 */

#ifndef TTERM_CONF
#define TTERM_CONF

//Device name in the prompt; with CWD support the prompt shows the working directory instead
#define TERM_NAME "Fibernet"

//Printer functions get the handle's port: the UART terminal and every FTP client have their own
#define EXTENDED_PRINTF 1

#define TERM_INPUTBUFFER_SIZE 128
#define TERM_HISTORYSIZE 16
#define TERM_PROG_BUFFER_SIZE 32

#define TERM_ENABLE_STARTUP_TEXT

//TERM_startTaskPerCommand stays off: RAM is tight and Fibernet's commands are not written for it. Commands run
//inline in the task that feeds the terminal (FIBER_termTask); interactive apps (top, iotop, tte) read their keys with
//FIBER_termGetKey (FiberTerm.c). The FTP server calls its commands directly (FTP.c).

//Working directory and the file commands (cat, ls, cd, mkdir) on the SD card
#define TERM_SUPPORT_CWD 1
//TTerm_cwd.c uses FS_newCWD without including its header
#include "FS.h"

//"reset" command
extern void __attribute__((noreturn)) __pic32_software_reset(void);
#define TERM_RESET_FUNCTION(X) __pic32_software_reset()

//The UART terminal, for debug output from libraries (utilH's util.c prints to it); set in FiberTerm.c
extern struct __TERMINAL_HANDLE__ * TERM_handle;

#define TERM_MALLOC(X) pvPortMalloc(X)
#define TERM_FREE(X) vPortFree(X)

/*
 * The banner is longer than one print call may be (SERIAL_PRINT_BUFFER_SIZE), so it is printed in parts by
 * FIBER_printBanner (FiberTerm.c), which returns an empty string for TTerm's own "%s" (TERM_printBootMessage).
 */
#ifdef TERM_ENABLE_STARTUP_TEXT
const char * FIBER_printBanner(void * handle);
#define TERM_startupText FIBER_printBanner(handle)
#endif

#endif
