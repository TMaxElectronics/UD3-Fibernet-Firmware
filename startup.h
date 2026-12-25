#ifndef STARTUP_INC
#define STARTUP_INC

#include <stdint.h>
#include "TTerm.h"
#include "ff.h"


typedef struct {
    uint8_t id;
    uint8_t struct_version;
    uint32_t unique_id[2];
    char udname[16];   
} EVENT_ID_RESPONSE;

#define EVENT_GET_INFO      1

//name and serial number of the UD3 (placeholders until it has answered our ID request)
extern char UD3_name[17];
extern char UD3_sn[12];
extern volatile unsigned deviceReady;

void startServices();
unsigned startupMINHandler(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port);
uint8_t CMD_getBLState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
uint8_t CMD_verify(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args);
unsigned BL_verifyFile(FIL * file, TERMINAL_HANDLE * handle);

#endif
