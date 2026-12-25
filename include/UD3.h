/*
 * Identity of the UD3 this Fibernet is attached to (UD3.c)
 */
#ifndef UD3_INC
#define UD3_INC

#include <stdint.h>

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
