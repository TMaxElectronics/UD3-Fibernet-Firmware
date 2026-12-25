#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "SPI.h"
#include "System.h"
#include "FiberComms.h"
#include "FS.h"
#include "diskio.h"
#include "ff.h"
#include "SerialLink.h"

//#define DEBUG

//set while the card is in the slot and initialised (written by the FS task only)
static volatile unsigned FS_cardReady = 0;
static TaskHandle_t FS_taskHandle = NULL;

/*
 * Called by the libraries before they touch the card (RtosFs when it mounts the volume, the SD driver before it
 * waits for the card): is the card there and initialised? The name comes from Pic32FastSd, whose own card task
 * powers the card up on this call; the Fibernet has no card power switching, so this only reports the state.
 * The FS task itself always gets 1, as it is the one initialising the card.
 */
uint32_t FS_clearPowerTimeout(){
    if(xTaskGetCurrentTaskHandle() == FS_taskHandle) return 1;
    return FS_cardReady;
}

void FS_task(void * params){
    FS_taskHandle = xTaskGetCurrentTaskHandle();
    SPIHandle_t * handle = SYS_initSpi(1, &RPA4R, 0, 5, 400000);
    disk_setSPIHandle(handle);
    
    FATFS * fso = pvPortMalloc(sizeof(FATFS));
    configASSERT(fso != NULL);
    
    unsigned SDState = 0;
    unsigned SDintialized = 0;
    
    while(1){
        unsigned currState = FS_isCardPresent();
        if(currState != SDState){
            SDState = currState;
            if(SDState){        //sd card was just connected
                //COMMS_eventHook(FS_CARD_CONNECTED);
                vTaskDelay(50);
            }else{              //sd card was just removed
                //COMMS_eventHook(FS_CARD_REMOVED);
                SDintialized = 0;
                FS_cardReady = 0;
                f_mount(NULL, "", 0);
                //the driver only initialises a card it believes is not initialised
                disk_uninitialize(0);
            }
        }
        
        if(SDState && !SDintialized){
            if(disk_initialize(0) == 0){
                SDintialized = 1;
                FS_cardReady = 1;
                //SERIAL_print("sd initialized\r\n");
                f_mount(fso, "", 0);
                f_chdir("/");
                
                
                //the bootloader has flashed /boot.hex (if it was valid), mark it as done so it isn't flashed again.
                //f_rename fails if the target exists, so remove an old one first
                FIL * file = f_open("/boot.hex", FA_READ);
                if(file){
                    f_close(file);
                    f_unlink("/bootDone.hex");
                    f_rename("/boot.hex", "/bootDone.hex");
                }
                
            }else{
                //SERIAL_print("sd no initialized\r\n");
            }
        }
        
        vTaskDelay(50/portTICK_PERIOD_MS);
    }
}

unsigned FS_isCardPresent(){
    return !PORTAbits.RA0;
}

//size of the path buffers: the longest path FatFs can handle plus the NUL
#define FS_PATH_BUFFER_SIZE (FF_MAX_LFN + 1)

//append "/" (if needed) and a path component to the path in dst (bounded to FS_PATH_BUFFER_SIZE). Returns 0 if it didn't fit
static unsigned FS_appendPathPart(char * dst, const char * part){
    size_t len = strlen(dst);
    unsigned needSlash = (len == 0 || dst[len - 1] != '/');
    size_t partLen = strlen(part);
    
    if(len + needSlash + partLen + 1 > FS_PATH_BUFFER_SIZE) return 0;
    
    if(needSlash) dst[len++] = '/';
    memcpy(&dst[len], part, partLen + 1);
    return 1;
}

/*
 * Resolves newPath (absolute, or relative to oldPath; may contain "." and "..") into a new absolute path.
 * Returns a string allocated with pvPortMalloc that the caller has to free. Returns NULL only if memory runs out.
 * A path that would be longer than FatFs can handle is cut off at the last component that fits (FatFs will then
 * just not find it).
 * Note: newPath is modified (the '/' separators are replaced with NULs).
 */
char * FS_newCWD(char * oldPath, char * newPath){
    uint8_t count = 1;
    
    char * cp = newPath;
    while(*(cp) != 0){
        if(*cp == '/' && count < 0xff) count ++;
        cp++;
    }
    
    char ** pathParts = pvPortMalloc(sizeof(char *) * count);
    char * temp = pvPortMalloc(FS_PATH_BUFFER_SIZE);
    if(pathParts == NULL || temp == NULL){
        vPortFree(pathParts);
        vPortFree(temp);
        return NULL;
    }
    
    //split the new path into its components
    cp = newPath;
    uint8_t currPart = 0;
    pathParts[0] = newPath;
    while(*(cp) != 0){
        if(*cp == '/' && currPart + 1 < count){
            pathParts[++currPart] = cp + 1;
            *cp = 0;
        }
        cp++;
    }
    
    currPart = 0; 
    
    if(*pathParts[0] != 0){  //the first position is a valid name -> append to current path
        #ifdef DEBUG
        SERIAL_print("copied old path (appending)\r\n");
        #endif
        strncpy(temp, oldPath, FS_PATH_BUFFER_SIZE - 1);
        temp[FS_PATH_BUFFER_SIZE - 1] = 0;
        if(temp[0] == 0) strcpy(temp, "/");
    }else{                  //the path starts with '/' -> absolute path
        strcpy(temp, "/");
        currPart++;
    }
    
    for(; currPart < count; currPart++){
        if(*pathParts[currPart] == 0){
            #ifdef DEBUG
            SERIAL_print("skipped empty part %d\r\n", currPart);
            #endif
        }else if(strcmp(pathParts[currPart], "..") == 0){
            FS_dirUp(temp);
            #ifdef DEBUG
            SERIAL_print("Part %d: \"%s\" (go back one)\r\n", currPart, pathParts[currPart]);
            #endif
        }else if(strcmp(pathParts[currPart], ".") == 0){
            #ifdef DEBUG
            SERIAL_print("Part %d: \"%s\" (skipped)\r\n", currPart, pathParts[currPart]);
            #endif
        }else{
            if(!FS_appendPathPart(temp, pathParts[currPart])) break;
            #ifdef DEBUG
            SERIAL_print("Part %d: \"%s\" (appended)\r\n", currPart, pathParts[currPart]);
            #endif
        }
    }
    
    char * ret = pvPortMalloc(strlen(temp) + 1);
    if(ret != NULL) strcpy(ret, temp);
    #ifdef DEBUG
    if(ret != NULL) SERIAL_print("newPath = \"%s\"\r\n", ret);
    #endif
    
    vPortFree(temp);
    vPortFree(pathParts);
    
    return ret;
}

//removes the last component of path (in place). Returns 0 if path already is the root (or empty)
uint8_t FS_dirUp(char * path){
    size_t len = strlen(path);
    if(len <= 1) return 0;
    
    uint16_t currPos = len - 1;
    
    //ignore a trailing '/'
    if(path[currPos] == '/'){
        path[currPos--] = 0;
    }
    
    while(path[currPos] != '/'){
        if(currPos == 0) break;
        currPos --;
    }
    
    path[currPos+1] = 0;
    
    return 1;
}
