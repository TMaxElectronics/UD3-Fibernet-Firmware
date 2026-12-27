/*
 * What the Fibernet knows about its UD3: name and serial number, from the UD3's answer to our ID request. Until
 * that answer has arrived, frames from the UD3 are not forwarded to the PC (UD3_handleStartupFrame).
 */
#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"
#include "UD3.h"
#include "FiberComms.h"
#include "NetConfig.h"
#include "min.h"
#include "min_id.h"
#include "Boot.h"
#include "LED.h"

//set once the UD3 has answered (not static: the host tests set it)
volatile unsigned deviceReady = 0;
//placeholders until then
static char UD3_name[17] = "unknown UD3";
static char UD3_sn[12] = "0";

//---- state (see UD3.h). Written by the monitor task and by the serial receive task (UD3_frameReceived)
//the start-up is over (the ID timeout has expired or the UD3 answered)
static volatile unsigned UD3_monitorRunning = 0;
//when the last valid frame came from the UD3
static volatile TickType_t UD3_lastFrameTick = 0;
//nothing came for UD3_LOST_TIMEOUT_MS
static volatile unsigned UD3_silent = 0;
//the bootloader answered the last probe, and no frame has come since
static volatile unsigned UD3_bootloaderSeen = 0;
//an ID request of the monitor is on its way: its answer is ours
static volatile unsigned UD3_pingPending = 0;

unsigned UD3_isReady(void){
    return deviceReady;
}

UD3State_t UD3_getState(void){
    if(!UD3_monitorRunning) return deviceReady ? UD3_STATE_OK : UD3_STATE_WAITING;
    if(deviceReady && !UD3_silent) return UD3_STATE_OK;
    if(UD3_bootloaderSeen) return UD3_STATE_BOOTLOADER;
    return deviceReady ? UD3_STATE_LOST : UD3_STATE_NOID;
}

const char * UD3_getStateName(void){
    switch(UD3_getState()){
        case UD3_STATE_WAITING:     return "waiting";
        case UD3_STATE_OK:          return "ok";
        case UD3_STATE_BOOTLOADER:  return "bootloader";
        case UD3_STATE_LOST:        return "lost";
        default:                    return "noid";
    }
}

void UD3_frameReceived(void){
    UD3_lastFrameTick = xTaskGetTickCount();
    //MIN frames come from the UD3's firmware, not from its bootloader
    UD3_bootloaderSeen = 0;
    UD3_silent = 0;
}

unsigned UD3_handleMonitorFrame(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port){
    if(port != COMMS_UART || min_id != MIN_ID_EVENT || len_payload == 0 || min_payload[0] != EVENT_GET_INFO) return 0;
    if(!UD3_pingPending) return 0;
    UD3_pingPending = 0;
    return 1;
}

//Ticks since the last frame of the UD3. The receive task (higher priority) may write a newer time between our reading
//of the clock and of its time: that is "just now", not the 49 days the subtraction alone would make of it (which
//counted as silence and sent a bootloader probe into the running link)
TickType_t UD3_ticksSince(TickType_t now, TickType_t lastFrame){
    TickType_t age = now - lastFrame;
    return ((int32_t) age < 0) ? 0 : age;
}

static void UD3_requestId(void){
    UD3_pingPending = 1;
    min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) "\x01", 1);
}

void UD3_startMonitor(void){
    UD3_monitorRunning = 1;
    xTaskCreate(UD3_monitorTask, APP_TASK_UD3_MONITOR_NAME, APP_TASK_UD3_MONITOR_STACK, NULL, APP_TASK_UD3_MONITOR_PRIO, NULL);
}

/*
 * Watches the UD3 after the start-up. Nothing here touches the network.
 *  - No ID yet: asks for it every round, as the start-up task did (frames from the UD3 aren't forwarded until then).
 *  - ID known: an idle UD3 sends nothing by itself, so after UD3_PING_AFTER_MS without a frame it is asked for its
 *    ID again every round; after UD3_LOST_TIMEOUT_MS without a frame it counts as lost, until a frame arrives.
 *  - Silent for UD3_LOST_TIMEOUT_MS (with or without ID): every UD3_PROBE_INTERVAL_MS the bootloader is probed
 *    (BOOT_probeBootloader). Never while frames arrive and never during a flash.
 */
void UD3_monitorTask(void * params){
    unsigned wasFlashing = 0;
    unsigned ledWaiting = 1;
    //the first probe is due right away: the UD3 had its time to answer
    TickType_t lastProbe = xTaskGetTickCount() - pdMS_TO_TICKS(UD3_PROBE_INTERVAL_MS);
    
    while(1){
        TickType_t now = xTaskGetTickCount();
        
        if(BOOT_isFlashRunning()){
            //the serial link belongs to the flash, and the UD3 can't answer
            wasFlashing = 1;
        }else{
            if(wasFlashing){
                //the UD3 restarts now: it gets the full time before it counts as silent again
                wasFlashing = 0;
                UD3_lastFrameTick = now;
                lastProbe = now;
            }
            
            TickType_t sinceFrame = UD3_ticksSince(now, UD3_lastFrameTick);
            unsigned silent = sinceFrame >= pdMS_TO_TICKS(UD3_LOST_TIMEOUT_MS);
            if(silent) UD3_silent = 1;
            
            //the error LED blinks while the UD3 is not there
            unsigned waiting = !deviceReady || silent;
            if(waiting != ledWaiting){
                ledWaiting = waiting;
                LED_setWaitingForID(waiting);
            }
            
            if(silent && (now - lastProbe) >= pdMS_TO_TICKS(UD3_PROBE_INTERVAL_MS)){
                lastProbe = now;
                int answered = BOOT_probeBootloader();
                //(a frame that arrived meanwhile wins: UD3_frameReceived clears the flag again on the next one)
                if(answered >= 0) UD3_bootloaderSeen = answered;
            }else if(!deviceReady || sinceFrame >= pdMS_TO_TICKS(UD3_PING_AFTER_MS)){
                UD3_requestId();
            }
        }
        
        vTaskDelay(pdMS_TO_TICKS(ID_RETRY_INTERVAL_MS));
    }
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
