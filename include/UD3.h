/*
 * Identity of the UD3 this Fibernet is attached to (UD3.c)
 */
#ifndef UD3_INC
#define UD3_INC

#include <stdint.h>
#include "FreeRTOS.h"

//the event that asks the UD3 for its ID, and the first byte of its answer
#define EVENT_GET_INFO      1

//the UD3's answer (has to match the UD3 firmware's struct, 28 bytes)
typedef struct {
    uint8_t id;
    uint8_t struct_version;
    uint32_t unique_id[2];
    char udname[16];   
} EVENT_ID_RESPONSE;

//1 once the UD3 has answered the ID request
unsigned UD3_isReady(void);
//ticks from lastFrame to now; 0 if lastFrame is the newer one (see UD3.c)
TickType_t UD3_ticksSince(TickType_t now, TickType_t lastFrame);

//What we know about the UD3 right now (reported in the discovery reply as UD3State=...)
typedef enum{
    UD3_STATE_WAITING,      //"waiting": start-up, the time to answer the ID request (ID_TIMEOUT_MS) is not over yet
    UD3_STATE_OK,           //"ok": it has answered the ID request and frames still come from it
    UD3_STATE_NOID,         //"noid": it never answered, and no bootloader answers either
    UD3_STATE_BOOTLOADER,   //"bootloader": it is silent and its Cypress bootloader answers
    UD3_STATE_LOST,         //"lost": it had answered, but nothing came from it for UD3_LOST_TIMEOUT_MS
} UD3State_t;
UD3State_t UD3_getState(void);
const char * UD3_getStateName(void);

//a valid MIN frame has arrived from the UD3 (any frame; called from the serial receive task)
void UD3_frameReceived(void);
//Starts the task that watches the UD3 once the start-up is through (the ID timeout is over or the UD3 has answered):
//it keeps asking for the ID until the UD3 answers, asks again when the UD3 is silent, and probes for the bootloader
//when it stays silent. It never touches the network: name, serial number, IP and MAC stay as they are
void UD3_startMonitor(void);
void UD3_monitorTask(void * params);
//Handler for MIN frames once the UD3 has answered: takes the answers to the monitor's own ID requests, which
//would otherwise be forwarded to the PC. Returns 1 if the frame was dealt with
unsigned UD3_handleMonitorFrame(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port);
//name and serial number (8 hex digits) of the UD3; "unknown UD3" and "0" until it has answered
const char * UD3_getName(void);
const char * UD3_getSerial(void);

//The serial number of a UD3: the CRC32 of its unique ID (as zlib's crc32, but without the final inversion)
uint32_t UD3_serialFromId(const uint8_t * id, uint32_t length);

//Handler for MIN frames while the UD3 hasn't answered yet (parameters as min_application_handler): takes the
//ID response (sets name, serial number and our MAC address) and throws away transport frames from the UD3.
//Returns 1 if the frame was dealt with, 0 if the normal handler has to take it
unsigned UD3_handleStartupFrame(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port);

#endif
