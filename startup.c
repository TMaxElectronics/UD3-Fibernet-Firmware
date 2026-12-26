/*
 * File:   startup.c
 * Author: Thorb
 *
 * Created on 27. Oktober 2020, 08:45
 */


#include <xc.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "min.h"
#include "FiberComms.h"
#include "UdpLink.h"
#include "min_id.h"
#include "startup.h"
#include "TTerm.h"
#include "LAN9250.h"
#include "ff.h"
#include "FS.h"
#include "FTP.h"
#include "System.h"
#include "SerialLink.h"
#include "NetConfig.h"
#include "UD3.h"
#include "Bootfile.h"
#include "LED.h"
#include "Board.h"

static void STARTUP_task();

void STARTUP_init(){
    BL_captureExitCode();
    
    BOARD_init();
    SERIAL_init(SERIAL_DEFAULT_BAUD, SERIAL_TX_PIN_REG, SERIAL_RX_PIN_CODE);
    LED_init();
    
    COMMS_init();
    
    TERM_addCommand(CMD_getBLState, "getBLState", "shows the last bootloader exit code", 0, &TERM_defaultList);
    TERM_addCommand(CMD_verify, "verify", "verifies a pic bootfile", 0, &TERM_defaultList);
    
    //create the FS task. (checks for SD card connection/removal)
    xTaskCreate(FS_task, APP_TASK_FS_NAME, APP_TASK_FS_STACK, NULL, APP_TASK_FS_PRIO, NULL);
    //TODO optimize stack usage and figure out why it needs to be this large
    
    xTaskCreate(STARTUP_task, APP_TASK_STARTUP_NAME, APP_TASK_STARTUP_STACK, NULL, APP_TASK_STARTUP_PRIO, NULL);
}



//wait for the UD3 to boot so we can get the id and calculate our mac address
static void STARTUP_task(void * params){
    
    vTaskDelay(pdMS_TO_TICKS(STARTUP_CONFIG_DELAY_MS));
    
    //the file can only be opened once the FS task has mounted the card: try a few times
    int configResult = -1;
    for(int i=0;i<STARTUP_CONFIG_TRIES;i++){
        configResult = NETCFG_loadFile(CONFIG_FILE_PATH);
        if(configResult >= 0){
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(STARTUP_CONFIG_DELAY_MS));
    }
    if(configResult < 0){
        COMMS_pushAlarm(ALARM_PRIO_WARN, "FiberNet: No config file starting default", ALARM_NO_VALUE);
        NETCFG_setDhcpEnabled(pdTRUE);
    }else if(configResult > 0){
        //a line that couldn't be read: all other lines are applied (also "dhcp = false"), the alarm's value is the line
        COMMS_pushAlarm(ALARM_PRIO_WARN, "FiberNet: error in config.ini, line", configResult);
    }

    COMMS_pushAlarm(ALARM_PRIO_INFO, "FiberNet: is waiting for ID", ALARM_NO_VALUE);
    
    //blink the error LED while we wait for the UD3
    LED_setWaitingForID(pdTRUE);
    
    //wait for UD3_handleStartupFrame to receive the response to MIN_ID_EVENT, and continously send the request.
    //If the UD3 doesn't answer (not running, or sitting in its bootloader) we start the network anyway after a
    //while, so Fibernet can still be reached (e.g. to flash the UD3 over FTP)
    TickType_t waitStart = xTaskGetTickCount();
    while(!UD3_isReady() && (xTaskGetTickCount() - waitStart) < pdMS_TO_TICKS(ID_TIMEOUT_MS)){
        vTaskDelay(pdMS_TO_TICKS(ID_REQUEST_INTERVAL_MS));
        min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) "\x01", 1);
    }
    
    //the configuration is ready -> start networking. From now on the MAC address can't change any more
    NETCFG_startStack();
    
    //create the listener tasks
    
    xTaskCreate(FTP_task, APP_TASK_FTP_NAME, APP_TASK_FTP_STACK, NULL, APP_TASK_FTP_PRIO, NULL);
    UDP_startTasks();
    
    //inform the UD3
    COMMS_pushAlarm(ALARM_PRIO_INFO, UD3_isReady() ? "FiberNet networking started" : "FiberNet networking started without UD3 ID (default MAC)", ALARM_NO_VALUE);
    
    //keep asking if the UD3 didn't answer yet. Until it does, frames from the UD3 aren't forwarded (UD3_handleStartupFrame)
    while(!UD3_isReady()){
        min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) "\x01", 1);
        vTaskDelay(pdMS_TO_TICKS(ID_RETRY_INTERVAL_MS));
    }
    LED_setWaitingForID(pdFALSE);
    
    //kill ourselves, as our job is done. Nice
    vTaskDelete(NULL);
}
