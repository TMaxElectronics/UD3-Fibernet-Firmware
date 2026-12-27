#include <xc.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "SPI.h"
#include "System.h"
#include "Board.h"
#include "AppConfig.h"
#include "Bootfile.h"
#include "FS.h"
#include "diskio.h"
#include "ff.h"
#include "SerialLink.h"

//set while the card is in the slot and initialised (written by the FS task only)
static volatile unsigned FS_cardReady = 0;
static TaskHandle_t FS_taskHandle = NULL;
static volatile FsState_t FS_state;

//polls between two tries to initialise a card that the driver gave up (once a second)
#define FS_REINIT_POLLS (1000 / FS_CARD_POLL_MS)

void FS_getState(FsState_t * state){
    *state = FS_state;
    state->ready = FS_cardReady && !FS_state.lost;
}

const char * FS_errorText(FRESULT result){
    switch(result){
        case FR_OK:                     return "no error";
        case FR_DISK_ERR:               return "SD card does not respond";
        case FR_INT_ERR:                return "file system is damaged";
        case FR_NOT_READY:              return "no SD card";
        case FR_NO_FILE:                return "file not found";
        case FR_NO_PATH:                return "folder not found";
        case FR_INVALID_NAME:           return "invalid name";
        case FR_DENIED:                 return "not allowed, or the card or folder is full";
        case FR_EXIST:                  return "exists already";
        case FR_INVALID_OBJECT:         return "SD card was removed or initialised again";
        case FR_WRITE_PROTECTED:        return "write protected";
        case FR_NOT_ENABLED:            return "no SD card";
        case FR_NO_FILESYSTEM:          return "SD card is not FAT formatted";
        case FR_TIMEOUT:                return "SD card is busy";
        case FR_LOCKED:                 return "file is in use";
        case FR_NOT_ENOUGH_CORE:        return "out of memory";
        case FR_TOO_MANY_OPEN_FILES:    return "too many open files";
        default:                        return "file system error";
    }
}

//RtosFs with its fixes has f_openEx, which returns the result code. Without them f_open returns the code in place of
//the pointer (1 to 19)
extern FIL * f_openEx(const TCHAR * path, BYTE mode, FRESULT * result) __attribute__((weak));

FIL * FS_open(const char * path, BYTE mode, FRESULT * result){
    FRESULT res = FR_OK;
    FIL * file;
    if(f_openEx != NULL){
        file = f_openEx(path, mode, &res);
    }else{
        file = f_open(path, mode);
        if((uintptr_t) file < 0x100){
            //no code at all: all we know is that it didn't work
            res = (file == NULL) ? FR_INT_ERR : (FRESULT) (uintptr_t) file;
            file = NULL;
        }
    }
    if(result != NULL) *result = res;
    return file;
}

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
    unsigned pollsSinceTry = 0;
    
    while(1){
        unsigned currState = BOARD_isCardPresent();
        FS_state.present = currState;
        if(currState != SDState){
            SDState = currState;
            if(SDState){        //sd card was just connected
                vTaskDelay(pdMS_TO_TICKS(FS_CARD_POLL_MS));
            }else{              //sd card was just removed
                SDintialized = 0;
                FS_cardReady = 0;
                FS_state.lost = 0;
                f_mount(NULL, "", 0);
                //the driver only initialises a card it believes is not initialised
                disk_uninitialize(0);
            }
        }
        
        if(SDState && !SDintialized){
            if(disk_initialize(0) == 0){
                SDintialized = 1;
                FS_cardReady = 1;
                FS_state.mounts++;
                f_mount(fso, "", 0);
                f_chdir("/");
                
                BL_markBootfileDone();
            }
        }else if(SDState && (disk_status(0) & STA_NOINIT)){
            //The driver gave the card up: a read or write failed, and its own try to initialise the card again failed
            //too. Before, nothing initialised a card a second time, so it stayed unusable until it was pulled or the
            //power was switched off. Keep trying; the volume stays mounted, FatFs reads it in again by itself. While
            //the card is not initialised the driver refuses everything at once, so nobody else is on the SPI bus
            if(!FS_state.lost){
                FS_state.lost = 1;
                FS_state.lostCount++;
                pollsSinceTry = 0;
            }
            if(++pollsSinceTry >= FS_REINIT_POLLS){
                pollsSinceTry = 0;
                if(disk_initialize(0) == 0) FS_state.lost = 0;
            }
        }
        
        vTaskDelay(pdMS_TO_TICKS(FS_CARD_POLL_MS));
    }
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
        strncpy(temp, oldPath, FS_PATH_BUFFER_SIZE - 1);
        temp[FS_PATH_BUFFER_SIZE - 1] = 0;
        if(temp[0] == 0) strcpy(temp, "/");
    }else{                  //the path starts with '/' -> absolute path
        strcpy(temp, "/");
        currPart++;
    }
    
    for(; currPart < count; currPart++){
        if(*pathParts[currPart] == 0){
        }else if(strcmp(pathParts[currPart], "..") == 0){
            FS_dirUp(temp);
        }else if(strcmp(pathParts[currPart], ".") == 0){
        }else{
            if(!FS_appendPathPart(temp, pathParts[currPart])) break;
        }
    }
    
    char * ret = pvPortMalloc(strlen(temp) + 1);
    if(ret != NULL) strcpy(ret, temp);
    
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
