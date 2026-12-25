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
#include "LAN9250.h"
#include "ff.h"
#include "FS.h"
#include "FTP.h"
#include "System.h"
#include "THex.h"
#include "SerialLink.h"
#include "NetConfig.h"
#include "UD3.h"
#include "LED.h"
#include "Board.h"

static void startupTask();
uint32_t BL_result;

void startServices(){
    BL_result = TMR2;
    TMR2 = 0;
    
    BOARD_init();
    SERIAL_init(SERIAL_DEFAULT_BAUD, SERIAL_TX_PIN_REG, SERIAL_RX_PIN_CODE);
    LED_init();
    
    COMMS_init();
    
    TERM_addCommand(CMD_getBLState, "getBLState", "shows the last bootloader exit code", 0, &TERM_defaultList);
    TERM_addCommand(CMD_verify, "verify", "verifies a pic bootfile", 0, &TERM_defaultList);
    
    //create the FS task. (checks for SD card connection/removal)
    xTaskCreate(FS_task, APP_TASK_FS_NAME, APP_TASK_FS_STACK, NULL, APP_TASK_FS_PRIO, NULL);
    //TODO optimize stack usage and figure out why it needs to be this large
    
    xTaskCreate(startupTask, APP_TASK_STARTUP_NAME, APP_TASK_STARTUP_STACK, NULL, APP_TASK_STARTUP_PRIO, NULL);
}



//wait for the UD3 to boot so we can get the id and calculate our mac address
static void startupTask(void * params){
    
    vTaskDelay(pdMS_TO_TICKS(STARTUP_CONFIG_DELAY_MS));
    
    int flag=0;
    for(int i=0;i<STARTUP_CONFIG_TRIES;i++){
        flag = !NETCFG_loadFile(CONFIG_FILE_PATH);
        if(flag==0){
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(STARTUP_CONFIG_DELAY_MS));
    }
    if(flag != 0){
        COMMS_pushAlarm(ALARM_PRIO_WARN, "FiberNet: No config file starting default", ALARM_NO_VALUE);
        DHCP_enable(pdTRUE);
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


uint8_t CMD_getBLState(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("shows the status given to us by the bootloader");
            return TERM_CMD_EXIT_SUCCESS;
        }
    }
    
    if(BL_result <= BOOTLOADER_EXIT_UPDATE_COMPLETE){
        ttprintf("BL_EXITCODE=%s\r\n", SYS_BOOTCODES[BL_result]);
    }else{
        ttprintf("BL_EXITCODE=%d (invalid)\r\n", BL_result);
    }
    
    return TERM_CMD_EXIT_SUCCESS;
}

uint8_t CMD_verify(TERMINAL_HANDLE * handle, uint8_t argCount, char ** args){
    uint8_t currArg = 0;
    for(;currArg<argCount; currArg++){
        if(strcmp(args[currArg], "-?") == 0){
            ttprintf("verifies a pic boot file\r\nUsage:\r\n\tverify [filename]");
            return TERM_CMD_EXIT_SUCCESS;
        }else{
            
            FIL* file = f_open(args[currArg], FA_READ);
            if(file){
                unsigned res = BL_verifyFile(file, handle);
                ttprintf("\"%s\" is %s\r\n", args[currArg], res ? "valid" : "invalid");
                f_close(file);
            }else{
                ttprintf("\"%s\" could not be found\r\n", args[currArg]);
            }
        }
    }
    
    return TERM_CMD_EXIT_SUCCESS;
}

unsigned BL_verifyFile(FIL * file, TERMINAL_HANDLE * handle){
    unsigned ret = 1;
    char * buff = pvPortMalloc(THEX_LINE_BUFFER_SIZE);
    THexFileInfo * fileInfo = pvPortMalloc(sizeof(THexFileInfo));
    if(buff == NULL || fileInfo == NULL){
        vPortFree(buff);
        vPortFree(fileInfo);
        return 0;
    }
    memset(fileInfo, 0, sizeof(THexFileInfo));
    
    uint32_t fileLength = f_size(file);
    if(fileLength == 0) fileLength = 1;    //an empty file is "valid", just avoid the division by zero
    uint32_t totalRead = 0;
    uint8_t perc = 0;
    uint8_t percTenth;
    uint8_t lastPerc = 0;
    TERM_sendVT100Code(handle, _VT100_CURSOR_DISABLE, 0);
    
    while(f_gets(buff, THEX_LINE_BUFFER_SIZE, file) != 0){
        THexResult_t res = THEX_parseString(fileInfo, buff, 0, 0);
        if(res == THEX_EOF) break;
        
        totalRead += strlen(buff);
        perc = (totalRead * 100) / fileLength;
        if(perc != lastPerc){
            lastPerc = perc;
            percTenth = perc / 10;
            ttprintf("scanning <%s%.*s%s%.*s%s> (%d%%)\r", TERM_getVT100Code(_VT100_FOREGROUND_COLOR, _VT100_GREEN), percTenth, SYS_fullBar, TERM_getVT100Code(_VT100_FOREGROUND_COLOR, _VT100_RED), 10-percTenth, SYS_emptyBar, TERM_getVT100Code(_VT100_FOREGROUND_COLOR, _VT100_WHITE), perc);
        }
        
        if(res != THEX_OK && res < 0x1000){ 
            ret = 0;
        }
    }
    
    TERM_sendVT100Code(handle, _VT100_CURSOR_ENABLE, 0);
    TERM_sendVT100Code(handle, _VT100_ERASE_LINE, 0);
    
    vPortFree(buff);
    vPortFree(fileInfo);
    return ret;
}