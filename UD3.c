/*
 * What the Fibernet knows about its UD3: name and serial number, from the UD3's answer to our ID request. Until
 * that answer has arrived, frames from the UD3 are not forwarded to the PC (UD3_handleStartupFrame).
 */
#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "UD3.h"
#include "FiberComms.h"
#include "NetConfig.h"
#include "min_id.h"

//set once the UD3 has answered (not static: the host tests set it)
volatile unsigned deviceReady = 0;
//placeholders until then
static char UD3_name[17] = "unknown UD3";
static char UD3_sn[12] = "0";

unsigned UD3_isReady(void){
    return deviceReady;
}

const char * UD3_getName(void){
    return UD3_name;
}

const char * UD3_getSerial(void){
    return UD3_sn;
}

//as long as the network is not ready, we won't process any data for the transport protocol, so we call this handler instead
unsigned UD3_handleStartupFrame(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port){
    switch(min_id){
        case MIN_ID_FORWARD:
            vPortFree(min_payload);
            break;
            
        case MIN_ID_EVENT:
            //the ID comes from the UD3. An event frame from the PC side is handled like any other frame from there
            if(port != COMMS_UART) return 0;
            if(len_payload == 0) break;
            switch(min_payload[0]){
                case EVENT_GET_INFO:
                    
                    if(deviceReady) return 0;
                    
                    //ignore truncated responses
                    if(len_payload < sizeof(EVENT_ID_RESPONSE)) break;
                    
                    EVENT_ID_RESPONSE * data = (EVENT_ID_RESPONSE *) min_payload;
                    
                    if(data->struct_version > 1) break;
                    
                    //we have received the info struct so we set all of our parameters
                    
                    //out serial number is the crc32 of the ID bytes, so lets calculate that
                    uint32_t serialNr = UD3_serialFromId((uint8_t *) &data->unique_id, sizeof(data->unique_id));
                    
                    //our MAC address is made from it (if the network isn't running yet)
                    NETCFG_setMacFromSerial(serialNr);
                    
                    //copy the UD3 name (the UD3 terminates it, but don't rely on that)
                    memcpy(UD3_name, data->udname, sizeof(data->udname));
                    UD3_name[sizeof(UD3_name) - 1] = 0;
                    
                    //convert the serial number into a hex string
                    snprintf(UD3_sn, sizeof(UD3_sn), "%x", serialNr);
                    
                    deviceReady = 1;
                    
                    break;
                    
                default:
                    break;
            }
            
            break;
          
        //if this is neither a frame to forward nor an event request, we just pass it onto the handler
        default:
            return 0;
    }
    
    return 1;
}

//thank you MIN, very cool
uint32_t UD3_serialFromId(const uint8_t * id, uint32_t length){
    uint32_t crc = 0xffffffff;
    for(uint32_t currByte = 0; currByte < length; currByte++){
        crc ^= id[currByte];
        for(uint32_t j = 0; j < 8; j++) {
            uint32_t mask = (uint32_t) -(crc & 1U);
            crc = (crc >> 1) ^ (0xedb88320U & mask);
        }
    }
    return crc;
}
