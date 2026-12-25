/*
 * File:   startup.c
 * Author: Thorb
 *
 * Created on 27. Oktober 2020, 08:45
 */


#include <xc.h>
#include <string.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_Sockets.h"
#include "min.h"
#include "FiberComms.h"
#include "min_id.h"
#include "startup.h"
#include "LAN9250.h"
#include "FatFs/include/ff.h"
#include "FS.h"
#include "FTP.h"
#include "System.h"
#include "THex/include/THex.h"
#include "SerialLink.h"
#include "ini.h"
#include "LED.h"
#include "ConfigPerformance.h"

uint8_t MAC_ADDRESS[6] = {DEF_MAC_ADDR};
uint8_t IP_ADDRESS[4] = {DEF_IP_ADDRESS};
uint8_t NETMASK[4] = {DEF_NETMASK};
uint8_t DNSIP[4] = {DEF_DNSIP};
uint8_t GATEWAYIP[4] = {DEF_GATEWAYIP};

//how long we wait for the UD3's ID before starting the network without it (default MAC address)
#define ID_TIMEOUT_MS           10000
//how often we ask for the ID while waiting, and afterwards in the background
#define ID_REQUEST_INTERVAL_MS  100
#define ID_RETRY_INTERVAL_MS    500

volatile unsigned deviceReady = 0;
char UD3_name[17] = "unknown UD3";
char UD3_sn[12] = "0";
static void startupTask();
static void crcReset();
static uint32_t crcProc(uint8_t byte);
static void prvSetupHardware();
uint32_t BL_result;
static volatile unsigned networkStarted = pdFALSE;

void startServices(){
    BL_result = TMR2;
    TMR2 = 0;
    
    prvSetupHardware();
    COMMS_init();
    
    TERM_addCommand(CMD_getBLState, "getBLState", "shows the last bootloader exit code", 0, &TERM_defaultList);
    TERM_addCommand(CMD_verify, "verify", "verifies a pic bootfile", 0, &TERM_defaultList);
    
    //create the FS task. (checks for SD card connection/removal)
    xTaskCreate(FS_task, "fs Task", configMINIMAL_STACK_SIZE + 200, NULL , tskIDLE_PRIORITY + 1, NULL);
    //TODO optimize stack usage and figure out why it needs to be this large
    
    xTaskCreate(startupTask, "startTsk", configMINIMAL_STACK_SIZE + 400, NULL , tskIDLE_PRIORITY + 2, NULL);
}



//as long as the network is not ready, we won't process any data for the transport protocol, so we call this handler instead
unsigned startupMINHandler(uint8_t min_id, uint8_t * min_payload, uint16_t len_payload, void * port){
    switch(min_id){
        case 0xff:
            vPortFree(min_payload);
            break;
            
        case MIN_ID_EVENT:
            if(len_payload == 0) break;
            switch(min_payload[0]){
                case EVENT_GET_INFO:
                    
                    if(deviceReady) return 0;
                    
                    //ignore truncated responses
                    if(len_payload < sizeof(EVENT_ID_RESPONSE)) break;
                    
                    crcReset();
                    EVENT_ID_RESPONSE * data = (EVENT_ID_RESPONSE *) min_payload;
                    
                    if(data->struct_version > 1) break;
                    
                    //we have received the info struct so we set all of our parameters
                    
                    //out serial number is the crc32 of the ID bytes, so lets calculate that
                    uint32_t serialNr = 0;
                    uint8_t * id = (uint8_t *) &data->unique_id;
                    uint8_t currByte = 0;
                    for(currByte = 0; currByte < 8; currByte ++) serialNr = crcProc(id[currByte]);
                    
#ifndef configUSE_DEFAULT_MAC
                    //copy the data to the mac adress array. Only possible before the network is started: if the ID
                    //arrives late we keep the default MAC address
                    if(!networkStarted) memcpy(&MAC_ADDRESS[2], &serialNr, 4);
#endif
                    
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

//store an address from the config file in one of the byte arrays FreeRTOS_IPInit() takes
static void storeIP(uint8_t * dst, const char * value){
    uint32_t ip = FreeRTOS_inet_addr(value);
    memcpy(dst, &ip, sizeof(ip));
}

static int handler(void* user, const char* section, const char* name, const char* value){
    #define MATCH(s, n) strcmp(section, s) == 0 && strcmp(name, n) == 0

    if (MATCH("network", "dhcp")) {
        if(strcmp(value,"false")==0){
            DHCP_enable(pdFALSE);
        }else{
            DHCP_enable(pdTRUE);  
        } 
    } else if (MATCH("network", "ip")) {
        //the addresses are only stored here, FreeRTOS_IPInit() applies them. With DHCP they are the fallback.
        //(they used to be applied only if "dhcp = false" came first, and netmask/gateway/dns were set as the IP)
        storeIP(IP_ADDRESS, value);
    } else if (MATCH("network", "netmask")) {
        storeIP(NETMASK, value);
    } else if (MATCH("network", "gateway")) {
        storeIP(GATEWAYIP, value);
    } else if (MATCH("network", "dns")) {
        storeIP(DNSIP, value);
    } else if (MATCH("com", "baudrate")) {
        int baud = atoi(value);
        if(baud > 0) SERIAL_setBaud(baud);
    } 


    return 1;
}

#define INI_N_TRYS 5

//wait for the UD3 to boot so we can get the id and calculate our mac address
static void startupTask(void * params){
    
    vTaskDelay(200);
    
    int flag=0;
    for(int i=0;i<INI_N_TRYS;i++){
        flag = ini_parse("config.ini", handler, NULL);
        if(flag==0){
            break;
        }
        vTaskDelay(200);
    }
    if(flag != 0){
        COMMS_pushAlarm(ALARM_PRIO_WARN, "FiberNet: No config file starting default", ALARM_NO_VALUE);
        DHCP_enable(pdTRUE);
    }

    COMMS_pushAlarm(ALARM_PRIO_INFO, "FiberNet: is waiting for ID", ALARM_NO_VALUE);
    
    //blink the error LED while we wait for the UD3
    LED_setWaitingForID(pdTRUE);
    
    //wait for the startupMINHandler to receive the response to MIN_ID_EVENT, and continously send the request.
    //If the UD3 doesn't answer (not running, or sitting in its bootloader) we start the network anyway after a
    //while, so Fibernet can still be reached (e.g. to flash the UD3 over FTP)
    TickType_t waitStart = xTaskGetTickCount();
    while(!deviceReady && (xTaskGetTickCount() - waitStart) < pdMS_TO_TICKS(ID_TIMEOUT_MS)){
        vTaskDelay(pdMS_TO_TICKS(ID_REQUEST_INTERVAL_MS));
        min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) "\x01", 1);
    }
    
    //the configuration is ready -> start networking. From now on the MAC address can't change any more
    networkStarted = pdTRUE;
    FreeRTOS_IPInit(IP_ADDRESS, NETMASK, GATEWAYIP, DNSIP, MAC_ADDRESS);
    
    //create the listener tasks
    
    xTaskCreate(FTP_task, "ftp Task", configMINIMAL_STACK_SIZE + 50, NULL , tskIDLE_PRIORITY + 1, NULL);
    xTaskCreate(COMMS_udpDataHandler, "udpRecv", configMINIMAL_STACK_SIZE + 50, NULL , tskIDLE_PRIORITY + 2, NULL);
    xTaskCreate(COMMS_udpDiscoverHandler, "udpDisc", configMINIMAL_STACK_SIZE + 50, NULL , tskIDLE_PRIORITY + 1, NULL);
    xTaskCreate(COMMS_statsHandler, "paCcount", configMINIMAL_STACK_SIZE , NULL , tskIDLE_PRIORITY + 1, NULL);
    
    //inform the UD3
    COMMS_pushAlarm(ALARM_PRIO_INFO, deviceReady ? "FiberNet networking started" : "FiberNet networking started without UD3 ID (default MAC)", ALARM_NO_VALUE);
    
    //keep asking if the UD3 didn't answer yet. Until it does, frames from the UD3 aren't forwarded (startupMINHandler)
    while(!deviceReady){
        min_send_frame(COMMS_UART, MIN_ID_EVENT, (uint8_t *) "\x01", 1);
        vTaskDelay(pdMS_TO_TICKS(ID_RETRY_INTERVAL_MS));
    }
    LED_setWaitingForID(pdFALSE);
    
    //kill ourselves, as our job is done. Nice
    vTaskDelete(NULL);
    
    while(1);
}

uint32_t currCrc = 0xffffffff;

static void crcReset(){
    currCrc = 0xffffffff;
}

//thank you MIN, very cool
static uint32_t crcProc(uint8_t byte){
    currCrc ^= byte;
    uint32_t j = 0;
    for(j = 0; j < 8; j++) {
        uint32_t mask = (uint32_t) -(currCrc & 1U);
        currCrc = (currCrc >> 1) ^ (0xedb88320U & mask);
    }
    return currCrc;
}

static void prvSetupHardware(){
	/* Configure the hardware for maximum performance. */
	vHardwareConfigurePerformance();

	/* Setup to use the external interrupt controller. */
	vHardwareUseMultiVectoredInterrupts();

	portENABLE_INTERRUPTS();
    
    /* initalize IO */
    TRISA = 0xffff; //start with everything tri-stated
    TRISB = 0xffff;
    ANSELA = 0;     //disable all analog inputs, otherwise any digital read returns 0
    ANSELB = 0;
    
    LATBSET = _LATB_LATB4_MASK | _LATB_LATB9_MASK;  //set CS lines
    
    TRISACLR = _TRISA_TRISA2_MASK | _TRISA_TRISA3_MASK | _TRISA_TRISA4_MASK;
    TRISBCLR = _TRISB_TRISB2_MASK | _TRISB_TRISB3_MASK | _TRISB_TRISB4_MASK | _TRISB_TRISB7_MASK | _TRISB_TRISB8_MASK | _TRISB_TRISB9_MASK | _TRISB_TRISB14_MASK | _TRISB_TRISB15_MASK;
    
    //enable pull up on the SD card detect pin
    CNPUASET = _CNPUA_CNPUA0_MASK;
    
    //Set LED pins to open drain and turn off r,g and b
    ODCASET = _ODCA_ODCA2_MASK;
    ODCBSET = _ODCB_ODCB2_MASK | _ODCB_ODCB3_MASK;
    LATASET = _LATA_LATA2_MASK;
    LATBSET = _LATB_LATB2_MASK | _LATB_LATB3_MASK;
    
    //turn on DMA
    DMACON = _DMACON_ON_MASK;
    DCRCCON = 0;
    
    T2CON = 0b1000000001111000;
    T3CON = 0b1000000001111000;
    
    SERIAL_init(460800, &RPA3R, 0b0001);

    LED_init();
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